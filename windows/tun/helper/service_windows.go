package main

import (
	"context"
	"encoding/binary"
	"errors"
	"io"
	"net"
	"os"
	"strings"
	"time"
	"unsafe"

	tun "github.com/metacubex/sing-tun"
	"github.com/tailscale/go-winio"
	"golang.org/x/sys/windows"
	"golang.org/x/sys/windows/svc"
)

type owner struct {
	sid   string
	image string
}

func process(pid uint32) (windows.Handle, owner, error) {
	return processWithAccess(pid, 0)
}

func processWithAccess(pid uint32, access uint32) (windows.Handle, owner, error) {
	h, err := windows.OpenProcess(windows.PROCESS_QUERY_LIMITED_INFORMATION|windows.SYNCHRONIZE|access, false, pid)
	if err != nil {
		return 0, owner{}, err
	}
	var token windows.Token
	if err = windows.OpenProcessToken(h, windows.TOKEN_QUERY, &token); err != nil {
		windows.CloseHandle(h)
		return 0, owner{}, err
	}
	defer token.Close()
	user, err := token.GetTokenUser()
	if err != nil {
		windows.CloseHandle(h)
		return 0, owner{}, err
	}
	var image [32768]uint16
	n := uint32(len(image))
	if err = windows.QueryFullProcessImageName(h, 0, &image[0], &n); err != nil {
		windows.CloseHandle(h)
		return 0, owner{}, err
	}
	path := windows.UTF16ToString(image[:n])
	// The service never resolves a network path on the caller's behalf.
	if len(path) < 4 || path[1:3] != ":\\" {
		windows.CloseHandle(h)
		return 0, owner{}, os.ErrPermission
	}
	root, _ := windows.UTF16PtrFromString(path[:3])
	if windows.GetDriveType(root) == windows.DRIVE_REMOTE {
		windows.CloseHandle(h)
		return 0, owner{}, os.ErrPermission
	}
	return h, owner{user.User.Sid.String(), path}, nil
}

func (o owner) authorize(c net.Conn, pid uint32) (windows.Handle, string, error) {
	var client uint32
	if err := windows.GetNamedPipeClientProcessId(tun.PipeHandle(c), &client); err != nil {
		return 0, "", err
	}
	gui, id, err := process(client)
	if err != nil {
		return 0, "", err
	}
	defer windows.CloseHandle(gui)
	if id.sid != o.sid || !strings.EqualFold(id.image, o.image) {
		return 0, "", os.ErrPermission
	}
	child, id, err := processWithAccess(pid, windows.PROCESS_DUP_HANDLE)
	if err != nil {
		return 0, "", err
	}
	var info windows.PROCESS_BASIC_INFORMATION
	err = windows.NtQueryInformationProcess(child, windows.ProcessBasicInformation, unsafe.Pointer(&info), uint32(unsafe.Sizeof(info)), nil)
	if err != nil || info.InheritedFromUniqueProcessId != uintptr(client) || id.sid != o.sid {
		windows.CloseHandle(child)
		return 0, "", os.ErrPermission
	}
	return child, id.image, nil
}

func (o owner) listen(name string, size int32) (net.Listener, error) {
	// Generic read and write with FILE_CREATE_PIPE_INSTANCE removed.
	// winio rejects remote clients.
	return winio.ListenPipe(name, &winio.PipeConfig{
		SecurityDescriptor: "D:P(A;;GA;;;SY)(A;;0x12019b;;;" + o.sid + ")",
		InputBufferSize:    size, OutputBufferSize: size,
	})
}

func accept(ctx context.Context, listener net.Listener) (net.Conn, error) {
	stop := context.AfterFunc(ctx, func() { listener.Close() })
	defer stop()
	return listener.Accept()
}

func (o owner) run(ctx context.Context, listener net.Listener) error {
	for {
		idle, cancel := context.WithTimeout(ctx, time.Minute)
		c, err := accept(idle, listener)
		cancel()
		if err != nil {
			if errors.Is(err, winio.ErrPipeListenerClosed) {
				return nil
			}
			return err
		}
		o.session(ctx, c)
		c.Close()
	}
}

func (o owner) Execute(_ []string, requests <-chan svc.ChangeRequest, status chan<- svc.Status) (bool, uint32) {
	status <- svc.Status{State: svc.StartPending}
	listener, err := o.listen(tun.ControlPipe, 64)
	if err != nil {
		return true, 1
	}
	defer listener.Close()
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	done := make(chan error, 1)
	go func() { done <- o.run(ctx, listener) }()
	active := svc.Status{State: svc.Running, Accepts: svc.AcceptStop | svc.AcceptShutdown}
	status <- active
	for {
		select {
		case err := <-done:
			if err != nil {
				return true, 2
			}
			return false, 0
		case request := <-requests:
			switch request.Cmd {
			case svc.Interrogate:
				status <- active
			case svc.Shutdown, svc.Stop:
				status <- svc.Status{State: svc.StopPending, WaitHint: 15000}
				cancel()
				<-done
				return false, 0
			}
		}
	}
}

func (o owner) session(parent context.Context, control net.Conn) {
	ctx, cancel := context.WithCancel(parent)
	defer cancel()
	stop := context.AfterFunc(ctx, func() { control.Close() })
	defer stop()
	deadline := time.Now().Add(25 * time.Second)
	control.SetDeadline(deadline)
	var pid uint32
	if binary.Read(control, binary.LittleEndian, &pid) != nil {
		return
	}
	child, image, err := o.authorize(control, pid)
	if err != nil {
		return
	}
	defer windows.CloseHandle(child)

	listener, err := o.listen(tun.SessionName(pid), 4096)
	if err != nil {
		return
	}
	defer listener.Close()
	if _, err = control.Write([]byte{1}); err != nil {
		return
	}
	// Observe cancellation even if the core never connects to the session pipe.
	commands := make(chan byte, 1)
	go func() {
		defer cancel()
		var command [1]byte
		if _, err := io.ReadFull(control, command[:]); err == nil {
			commands <- command[0]
			_, _ = io.ReadFull(control, command[:])
		}
	}()
	prepared, abort := context.WithDeadline(ctx, deadline)
	defer abort()
	session, err := accept(prepared, listener)
	if err != nil {
		return
	}
	defer session.Close()
	stopSession := context.AfterFunc(ctx, func() { session.Close() })
	defer stopSession()
	var remote uint32
	if windows.GetNamedPipeClientProcessId(tun.PipeHandle(session), &remote) != nil || remote != pid {
		return
	}
	if state, err := windows.WaitForSingleObject(child, 0); err != nil || state != uint32(windows.WAIT_TIMEOUT) {
		return
	}
	session.SetDeadline(deadline)
	device, err := tun.PrepareSharedTun(session, child)
	if err != nil {
		return
	}
	defer device.Close()
	// With the handles delivered, the pipe only tracks core lifetime.
	go func() {
		defer cancel()
		var end [1]byte
		_, _ = session.Read(end[:])
	}()
	var command byte
	select {
	case <-ctx.Done():
		return
	case command = <-commands:
	}
	if command != 2 && command != 3 {
		return
	}
	if err = device.Commit(image, command == 3); err != nil {
		return
	}
	if _, err = control.Write([]byte{2}); err != nil {
		return
	}
	control.SetDeadline(time.Time{})
	session.SetDeadline(time.Time{})

	<-ctx.Done()
}
