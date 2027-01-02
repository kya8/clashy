package main

import (
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"syscall"
	"unsafe"

	tun "github.com/metacubex/sing-tun"
	"golang.org/x/sys/windows"
	"golang.org/x/sys/windows/svc"
	"golang.org/x/sys/windows/svc/mgr"
)

var version = "Local"

func main() {
	if err := run(os.Args[1:]); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

func run(args []string) error {
	if len(args) == 3 && args[0] == "serve" {
		tun.TunnelType = "Clashy"
		return svc.Run(tun.ServiceName, owner{args[1], args[2]})
	}
	if !windows.GetCurrentProcessToken().IsElevated() {
		return os.ErrPermission
	}
	if len(args) == 1 && args[0] == "remove" {
		return manage(nil)
	}
	if len(args) != 2 || args[0] != "install" {
		return os.ErrInvalid
	}
	pid, err := strconv.ParseUint(args[1], 10, 32)
	if err != nil {
		return err
	}
	h, id, err := process(uint32(pid))
	if err != nil {
		return err
	}
	defer windows.CloseHandle(h)
	return manage(&id)
}

func stopService(s *mgr.Service) error {
	state, err := s.Query()
	if err != nil || state.State == svc.Stopped {
		return err
	}
	// SCM can report Stopped before the executable's final mapping closes.
	process, err := windows.OpenProcess(windows.SYNCHRONIZE, false, state.ProcessId)
	if err != nil {
		return err
	}
	defer windows.CloseHandle(process)
	if state.State != svc.StopPending {
		if _, err = s.Control(svc.Stop); err != nil && !errors.Is(err, windows.ERROR_SERVICE_NOT_ACTIVE) {
			return err
		}
	}
	result, err := windows.WaitForSingleObject(process, 20000)
	if err == nil && result != windows.WAIT_OBJECT_0 {
		return os.ErrDeadlineExceeded
	}
	return err
}

// Copy only this running installer image into a new file under Program Files.
// No DLLs, paths from the subscription or user-selected binaries are installed.
func deploy(path string) error {
	image, err := os.Executable()
	if err != nil {
		return err
	}
	src, err := os.Open(image)
	if err != nil {
		return err
	}
	defer src.Close()
	file, err := os.CreateTemp(filepath.Dir(path), "ClashyTun-*.tmp")
	if err != nil {
		return err
	}
	defer os.Remove(file.Name())
	_, err = io.Copy(file, src)
	closeErr := file.Close()
	if err != nil {
		return err
	}
	if closeErr != nil {
		return closeErr
	}
	return os.Rename(file.Name(), path)
}

// A previous install can leave this directory behind. Never follow a junction
// or place a SYSTEM executable under a directory writable by ordinary users.
func checkServiceDir(dir windows.Handle) error {
	var info windows.ByHandleFileInformation
	if err := windows.GetFileInformationByHandle(dir, &info); err != nil {
		return err
	}
	if info.FileAttributes&(windows.FILE_ATTRIBUTE_DIRECTORY|windows.FILE_ATTRIBUTE_REPARSE_POINT) != windows.FILE_ATTRIBUTE_DIRECTORY {
		return os.ErrPermission
	}
	sd, err := windows.GetSecurityInfo(dir, windows.SE_FILE_OBJECT, windows.OWNER_SECURITY_INFORMATION|windows.DACL_SECURITY_INFORMATION)
	if err != nil {
		return err
	}
	trusted := func(sid *windows.SID) bool {
		return sid.IsWellKnown(windows.WinBuiltinAdministratorsSid) || sid.IsWellKnown(windows.WinLocalSystemSid)
	}
	owner, _, err := sd.Owner()
	if err != nil || owner == nil || !trusted(owner) {
		return os.ErrPermission
	}
	acl, _, err := sd.DACL()
	if err != nil || acl == nil {
		return os.ErrPermission
	}
	for i := uint32(0); i < uint32(acl.AceCount); i++ {
		var ace *windows.ACCESS_ALLOWED_ACE
		if err := windows.GetAce(acl, i, &ace); err != nil {
			return err
		}
		if ace.Header.AceType != windows.ACCESS_ALLOWED_ACE_TYPE {
			return os.ErrPermission
		}
		if ace.Mask&^(windows.FILE_GENERIC_READ|windows.FILE_GENERIC_EXECUTE) != 0 &&
			!trusted((*windows.SID)(unsafe.Pointer(&ace.SidStart))) {
			return os.ErrPermission
		}
	}
	return nil
}

func manage(user *owner) error {
	// Serialize installers across sessions without blocking the directory writes
	// required for the atomic rename in deploy.
	mutex, _ := windows.UTF16PtrFromString(`Global\ClashyTunInstaller`)
	lock, err := windows.CreateMutex(nil, false, mutex)
	if lock != 0 {
		defer windows.CloseHandle(lock)
	}
	if err != nil {
		return err
	}
	programs, err := windows.KnownFolderPath(windows.FOLDERID_ProgramFiles, 0)
	if err != nil {
		return err
	}
	dir := filepath.Join(programs, "Clashy")
	name, err := windows.UTF16PtrFromString(dir)
	if err != nil {
		return err
	}
	policy, err := windows.SecurityDescriptorFromString("O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FRFX;;;BU)")
	if err != nil {
		return err
	}
	attrs := windows.SecurityAttributes{SecurityDescriptor: policy}
	attrs.Length = uint32(unsafe.Sizeof(attrs))
	err = windows.CreateDirectory(name, &attrs)
	if err != nil && !errors.Is(err, windows.ERROR_ALREADY_EXISTS) {
		return err
	}
	removeDir := err == nil
	// Pin the validated directory against renames for the whole operation.
	handle, err := windows.CreateFile(name, windows.READ_CONTROL|windows.FILE_READ_ATTRIBUTES, windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE,
		nil, windows.OPEN_EXISTING, windows.FILE_FLAG_BACKUP_SEMANTICS|windows.FILE_FLAG_OPEN_REPARSE_POINT, 0)
	if err != nil {
		return err
	}
	defer func() {
		windows.CloseHandle(handle)
		if removeDir {
			windows.RemoveDirectory(name) // Only succeeds if empty.
		}
	}()
	if err = checkServiceDir(handle); err != nil {
		return err
	}
	path := filepath.Join(dir, "ClashyTunService.exe")
	manager, err := mgr.Connect()
	if err != nil {
		return err
	}
	defer manager.Disconnect()
	service, err := manager.OpenService(tun.ServiceName)
	if err == nil {
		defer service.Close()
		config, err := service.Config()
		if err != nil {
			return err
		}
		if !strings.HasPrefix(config.BinaryPathName, syscall.EscapeArg(path)+" serve ") {
			return os.ErrPermission
		}
		if err = stopService(service); err != nil {
			return err
		}
		if user == nil {
			file, err := windows.UTF16PtrFromString(path)
			if err != nil {
				return err
			}
			if err = windows.DeleteFile(file); err != nil && !os.IsNotExist(err) {
				return err
			}
			removeDir = true
			return service.Delete()
		}
	} else if !errors.Is(err, windows.ERROR_SERVICE_DOES_NOT_EXIST) {
		return err
	} else {
		if user == nil {
			return nil
		}
		if _, err := os.Lstat(path); !os.IsNotExist(err) {
			return os.ErrExist
		}
	}

	sd, err := windows.SecurityDescriptorFromString("D:P(A;;0xf01ff;;;SY)(A;;0xf01ff;;;BA)(A;;0x14;;;" + user.sid + ")")
	if err != nil {
		return err
	}
	acl, _, err := sd.DACL()
	if err != nil {
		return err
	}
	if err = deploy(path); err != nil {
		return err
	}
	config := mgr.Config{
		DisplayName: "Clashy TUN Helper " + version, StartType: mgr.StartManual,
		ServiceType: windows.SERVICE_WIN32_OWN_PROCESS, ErrorControl: mgr.ErrorNormal,
	}
	creating := service == nil
	if creating {
		service, err = manager.CreateService(tun.ServiceName, path, config, "serve", user.sid, user.image)
		if err != nil {
			return errors.Join(err, os.Remove(path))
		}
		defer service.Close()
	} else {
		config.BinaryPathName = syscall.EscapeArg(path) + " serve " + user.sid + " " + syscall.EscapeArg(user.image)
		if err = service.UpdateConfig(config); err != nil {
			return err
		}
	}
	err = windows.SetSecurityInfo(service.Handle, windows.SE_SERVICE, windows.DACL_SECURITY_INFORMATION, nil, nil, acl, nil)
	if err != nil && creating {
		if cleanup := service.Delete(); cleanup != nil {
			return errors.Join(err, cleanup)
		}
		return errors.Join(err, os.Remove(path))
	}
	removeDir = false
	return err
}
