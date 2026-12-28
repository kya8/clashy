package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"os"
	"os/signal"
	"strconv"
	"sync"
	"syscall"
	"time"

	"github.com/godbus/dbus/v5"
	"github.com/vishvananda/netlink"
	"golang.org/x/sys/unix"
)

const name = "io.github.kya8.Clashy.Tun"
const path = dbus.ObjectPath("/io/github/kya8/Clashy/Tun")

type service struct {
	mu              sync.Mutex
	bus             *dbus.Conn
	uid             uint32
	owner           dbus.Sender
	tun             tunnel
	monitor, notify *os.File
	lock            *os.File
	committed       bool
	timeout         *time.Timer
}

func failure(err error) *dbus.Error {
	if err == nil {
		return nil
	}
	return dbus.NewError(name+".Failure", []any{err.Error()})
}

func ownerMatch(sender dbus.Sender) []dbus.MatchOption {
	return []dbus.MatchOption{
		dbus.WithMatchSender("org.freedesktop.DBus"), dbus.WithMatchInterface("org.freedesktop.DBus"),
		dbus.WithMatchMember("NameOwnerChanged"), dbus.WithMatchArg(0, string(sender)),
	}
}

func (s *service) Prepare(sender dbus.Sender, version uint32, config string) (dbus.UnixFD, *dbus.Error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if version != 1 {
		return -1, failure(errors.New("update the Clashy TUN helper in Settings"))
	}
	if s.owner != "" || len(config) > 32768 {
		return -1, failure(errors.New("TUN is busy or the request is too large"))
	}
	if err := s.bus.AddMatchSignal(ownerMatch(sender)...); err != nil {
		return -1, failure(err)
	}
	defer func() {
		if s.owner == "" {
			s.bus.RemoveMatchSignal(ownerMatch(sender)...)
		}
	}()
	var uid uint32
	err := s.bus.BusObject().Call("org.freedesktop.DBus.GetConnectionUnixUser", 0, string(sender)).Store(&uid)
	if err != nil || uid != s.uid {
		return -1, failure(errors.New("TUN is not installed for this account"))
	}
	s.lock, err = os.OpenFile("/run/clashy-tun.lock", os.O_CREATE|os.O_RDWR, 0600)
	if err != nil {
		return -1, failure(err)
	}
	if err = unix.Flock(int(s.lock.Fd()), unix.LOCK_EX|unix.LOCK_NB); err != nil {
		s.lock.Close()
		return -1, failure(errors.New("TUN helper installation in progress"))
	}
	exe, e := os.Stat("/proc/self/exe")
	installed, i := os.Stat("/usr/local/libexec/clashy-tun")
	if e != nil || i != nil || !os.SameFile(exe, installed) {
		s.lock.Close()
		return -1, failure(errors.New("the TUN helper changed, try again in a few seconds"))
	}
	if err = repair(); err != nil {
		s.lock.Close()
		return -1, failure(fmt.Errorf("cleaning up old TUN rules: %w", err))
	}
	s.owner = sender
	s.timeout.Reset(90 * time.Second)
	if err = json.Unmarshal([]byte(config), &s.tun.settings); err == nil {
		err = s.tun.prepare()
	}
	if err == nil {
		// SELinux may prevent the system bus from holding /dev/net/tun.
		// Send it directly to the app over the session's private socket.
		var pair [2]int
		pair, err = unix.Socketpair(unix.AF_UNIX, unix.SOCK_SEQPACKET|unix.SOCK_CLOEXEC, 0)
		if err == nil {
			s.monitor, s.notify = os.NewFile(uintptr(pair[0]), "session"), os.NewFile(uintptr(pair[1]), "monitor")
			err = unix.Sendmsg(pair[1], []byte{1}, unix.UnixRights(*s.tun.fd), nil, unix.MSG_NOSIGNAL)
		}
	}
	if err != nil {
		return -1, failure(errors.Join(err, s.resetTunnel()))
	}
	return dbus.UnixFD(s.monitor.Fd()), nil
}

func (s *service) Commit(sender dbus.Sender) *dbus.Error {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.owner != sender || s.committed {
		return failure(errors.New("no pending tunnel"))
	}
	if err := s.tun.commit(s.bus); err != nil {
		return failure(errors.Join(err, s.clear()))
	}
	s.committed = true
	s.timeout.Stop()
	return nil
}

func (s *service) Stop(sender dbus.Sender) *dbus.Error {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.owner == "" {
		// A client may be reconnecting after an unclean helper exit.
		return failure(repair())
	}
	if s.owner != sender {
		return failure(errors.New("another session owns the tunnel"))
	}
	return failure(s.clear())
}

func (s *service) clear() error {
	if s.owner == "" {
		return nil
	}
	s.bus.RemoveMatchSignal(ownerMatch(s.owner)...)
	return s.resetTunnel()
}

func (s *service) resetTunnel() error {
	err := repair()
	if s.tun.link != nil {
		// The core may still hold its copy if Clashy disappeared unexpectedly.
		if link, e := netlink.LinkByIndex(s.tun.link.Attrs().Index); e == nil && link.Attrs().Name == s.tun.link.Attrs().Name {
			err = errors.Join(err, netlink.LinkDel(link))
		}
	}
	if s.tun.fd != nil {
		err = errors.Join(err, unix.Close(*s.tun.fd))
	}
	if s.notify != nil {
		s.notify.Close()
		s.monitor.Close()
	}
	s.lock.Close()
	s.tun, s.owner, s.committed = tunnel{}, "", false
	s.timeout.Reset(5 * time.Second)
	return err
}

func serve(uid uint32) error {
	ctx, cancel := signal.NotifyContext(context.Background(), syscall.SIGTERM, syscall.SIGINT)
	defer cancel()
	bus, err := dbus.ConnectSystemBus()
	if err != nil {
		return err
	}
	defer bus.Close()
	s := service{bus: bus, uid: uid, timeout: time.NewTimer(10 * time.Second)}
	changes := make(chan *dbus.Signal, 32)
	bus.Signal(changes)
	links := make(chan netlink.LinkUpdate, 16)
	if err = netlink.LinkSubscribe(links, ctx.Done()); err != nil {
		return err
	}
	if err = bus.Export(&s, path, name); err != nil {
		return err
	}
	reply, err := bus.RequestName(name, dbus.NameFlagDoNotQueue)
	if err != nil {
		return err
	}
	if reply != dbus.RequestNameReplyPrimaryOwner {
		return errors.New("another TUN helper is running")
	}
	for {
		select {
		case change := <-changes:
			if change == nil {
				return s.shutdown()
			}
			s.mu.Lock()
			if s.owner != "" && change.Sender == "org.freedesktop.DBus" && len(change.Body) == 3 && change.Body[0] == string(s.owner) && change.Body[2] == "" {
				if err := s.clear(); err != nil {
					log.Print(err)
				}
			}
			s.mu.Unlock()
		case link, ok := <-links:
			if !ok {
				return s.shutdown()
			}
			s.mu.Lock()
			if s.tun.link != nil && int(link.Index) == s.tun.link.Attrs().Index &&
				(link.Header.Type == unix.RTM_DELLINK || (s.committed && link.Flags&unix.IFF_UP == 0)) {
				if err := s.clear(); err != nil {
					log.Print(err)
				}
			}
			s.mu.Unlock()
		case <-s.timeout.C:
			return s.shutdown()
		case <-ctx.Done():
			return s.shutdown()
		}
	}
}

func (s *service) shutdown() error {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.clear()
}

func main() {
	if os.Geteuid() != 0 || len(os.Args) != 2 {
		log.Fatal("Start the TUN helper via the system bus")
	}
	uid, err := strconv.ParseUint(os.Args[1], 10, 32)
	if err != nil || uid == 0 {
		log.Fatal("Invalid user account")
	}
	if err = serve(uint32(uid)); err != nil {
		log.Fatal(err)
	}
}
