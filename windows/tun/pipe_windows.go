// This file is compiled in the pinned sing-tun package, on Windows only.
package tun

import (
	"context"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/netip"
	"os"
	"strings"
	"time"

	"github.com/tailscale/go-winio"
	"golang.org/x/sys/windows"
	"golang.org/x/sys/windows/svc/mgr"
)

const ServiceName = "ClashyTun"
const ControlPipe = `\\.\pipe\Clashy.Tun.2`

func SessionName(pid uint32) string {
	return fmt.Sprintf("%s.%d", ControlPipe, pid)
}

func PipeHandle(c net.Conn) windows.Handle {
	return windows.Handle(c.(interface{ Fd() uintptr }).Fd())
}

// Keep the privileged request independent of the internal Options type.
type adapterSettings struct {
	Name                   string
	MTU                    uint32
	IPv4, IPv6             []netip.Prefix
	Routes4, Routes6       []netip.Prefix
	Exclude4, Exclude6     []netip.Prefix
	DNSMode                string
	AutoRoute, StrictRoute bool
}

func (s *adapterSettings) validate() error {
	if len(s.Name) == 0 || len(s.Name) > 64 || strings.ContainsAny(s.Name, "\x00/\\:\r\n") ||
		s.MTU < 576 || s.MTU > 65535 || len(s.IPv6) > 0 && s.MTU < 1280 ||
		len(s.IPv4)+len(s.IPv6) == 0 || len(s.IPv4)+len(s.IPv6) > 16 {
		return os.ErrInvalid
	}
	switch s.DNSMode {
	case "", DNSModeDisabled, DNSModeNative, DNSModeHijack:
	default:
		return os.ErrInvalid
	}
	for i, prefixes := range [][]netip.Prefix{s.IPv4, s.IPv6, s.Routes4, s.Routes6, s.Exclude4, s.Exclude6} {
		if len(prefixes) > 1024 {
			return os.ErrInvalid
		}
		for _, p := range prefixes {
			if !p.IsValid() || p.Addr().Is4() != (i%2 == 0) || p.Addr().Is4In6() ||
				(i < 2 && (!p.Addr().IsGlobalUnicast() || p.Bits() == 0)) {
				return os.ErrInvalid
			}
		}
	}
	return nil
}

func checkServer(c net.Conn) error {
	var pid uint32
	if err := windows.GetNamedPipeServerProcessId(PipeHandle(c), &pid); err != nil {
		return err
	}
	scm, err := windows.OpenSCManager(nil, nil, windows.SC_MANAGER_CONNECT)
	if err != nil {
		return err
	}
	defer windows.CloseServiceHandle(scm)
	name, _ := windows.UTF16PtrFromString(ServiceName)
	h, err := windows.OpenService(scm, name, windows.SERVICE_QUERY_STATUS)
	if err != nil {
		return err
	}
	service := mgr.Service{Handle: h}
	defer service.Close()
	status, err := service.Query()
	if err != nil {
		return err
	}
	if status.ProcessId != pid || pid == 0 {
		return os.ErrPermission
	}
	return nil
}

func openSharedTun(o Options) (WinTun, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	c, err := winio.DialPipeAccess(ctx, SessionName(windows.GetCurrentProcessId()), 0x12019b)
	if err != nil {
		return nil, err
	}
	connected := false
	defer func() {
		if !connected {
			c.Close()
		}
	}()
	if err = checkServer(c); err != nil {
		return nil, err
	}
	c.SetDeadline(time.Now().Add(12 * time.Second))
	request, err := json.Marshal(adapterSettings{
		Name: o.Name, MTU: o.MTU, IPv4: o.Inet4Address, IPv6: o.Inet6Address,
		Routes4: o.Inet4RouteAddress, Routes6: o.Inet6RouteAddress,
		Exclude4: o.Inet4RouteExcludeAddress, Exclude6: o.Inet6RouteExcludeAddress,
		DNSMode: o.DNSMode, AutoRoute: o.AutoRoute, StrictRoute: o.StrictRoute,
	})
	if err != nil {
		return nil, err
	}
	if len(request) > 65535 {
		return nil, os.ErrInvalid
	}
	if err = binary.Write(c, binary.LittleEndian, uint16(len(request))); err != nil {
		return nil, err
	}
	if _, err = c.Write(request); err != nil {
		return nil, err
	}
	var handles ringHandles
	for i := range handles {
		if i == section {
			if _, err := c.Write([]byte{1}); err != nil {
				handles.close()
				return nil, err
			}
		}
		var value uint64
		if err := binary.Read(c, binary.LittleEndian, &value); err != nil {
			handles.close()
			return nil, err
		}
		if value == 0 {
			handles.close()
			return nil, errors.New("helper could not prepare Wintun shared memory")
		}
		handles[i] = windows.Handle(value)
	}
	view, err := handles.mapView()
	if err != nil {
		handles.close()
		return nil, err
	}
	c.SetDeadline(time.Time{})
	connected = true
	return newSharedTun(c, handles, view, o.MTU), nil
}

// PrepareSharedTun creates an adapter for the authenticated child. The service
// commits routes only after Clashy has verified the core's listener.
func PrepareSharedTun(c net.Conn, child windows.Handle) (*NativeTun, error) {
	var length uint16
	if err := binary.Read(c, binary.LittleEndian, &length); err != nil {
		return nil, err
	}
	data := make([]byte, int(length))
	if _, err := io.ReadFull(c, data); err != nil {
		return nil, err
	}
	var s adapterSettings
	if err := json.Unmarshal(data, &s); err != nil {
		return nil, err
	}
	if err := s.validate(); err != nil {
		return nil, err
	}
	o := Options{
		Name: s.Name, MTU: s.MTU, Inet4Address: s.IPv4, Inet6Address: s.IPv6,
		Inet4RouteAddress: s.Routes4, Inet6RouteAddress: s.Routes6,
		Inet4RouteExcludeAddress: s.Exclude4, Inet6RouteExcludeAddress: s.Exclude6,
		DNSMode: s.DNSMode, AutoRoute: s.AutoRoute, StrictRoute: s.StrictRoute,
	}
	routes, err := o.BuildAutoRouteRanges(false)
	if err != nil || len(routes) > 4096 {
		return nil, os.ErrInvalid
	}
	if _, err := net.InterfaceByName(o.Name); err == nil {
		return nil, os.ErrExist
	}
	t, err := newAdapter(o, true)
	if err != nil {
		return nil, err
	}
	if err = t.shared.share(c, child); err != nil {
		t.Close()
		return nil, err
	}
	return t, nil
}
