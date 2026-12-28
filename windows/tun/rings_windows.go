// Compiled into sing-tun. Wintun 0.14.1 uses two memory rings and two
// auto-reset events. Its public StartSession allocates process-private
// memory, so the service must register our shared section with the driver.
// See https://github.com/WireGuard/wintun/blob/0.14.1/driver/wintun.c
package tun

import (
	"encoding/binary"
	"io"
	"os"
	"sync/atomic"
	"unsafe"

	"golang.org/x/sys/windows"
)

const (
	ringCapacity = 8 << 20
	maxPayload   = 65535
	// CTL_CODE(51820, 0x970, METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA)
	registerRingIOCTL = 0xca6ce5c0
)

type packetRing struct {
	head, tail, alertable atomic.Uint32
	// A packet crossing the end stays contiguous in the extra space.
	data [ringCapacity + 65536]byte
}

// Directions are from Wintun's perspective.
type ringPair struct{ send, receive packetRing }

const (
	sendReady = iota
	receiveReady
	section
)

type ringHandles [3]windows.Handle

func (h ringHandles) close() {
	for _, handle := range h {
		if handle != 0 {
			windows.CloseHandle(handle)
		}
	}
}

func (h ringHandles) mapView() (*ringPair, error) {
	addr, err := windows.MapViewOfFile(h[section], windows.FILE_MAP_READ|windows.FILE_MAP_WRITE, 0, 0, unsafe.Sizeof(ringPair{}))
	if err != nil {
		return nil, err
	}
	// MapViewOfFile returns a native pointer as uintptr. The section is
	// outside the Go heap and remains mapped until unmap.
	return *(**ringPair)(unsafe.Pointer(&addr)), nil
}

func (v *ringPair) unmap() {
	windows.UnmapViewOfFile(uintptr(unsafe.Pointer(v)))
}

// Owned only by the service. The core never receives the device handle.
type ringRegistration struct {
	device  windows.Handle
	handles ringHandles
	view    *ringPair
}

func (r *ringRegistration) close() {
	// Closing the device unregisters the rings and releases the locked pages.
	if r.device != 0 && r.device != windows.InvalidHandle {
		windows.CloseHandle(r.device)
	}
	if r.view != nil {
		r.view.unmap()
	}
	r.handles.close()
}

func registerRings(name string) (*ringRegistration, error) {
	// Wintun creates a software device using the GUID we supplied. Resolve
	// only that device's network interface, never a path from the client.
	netClass := windows.GUID{Data1: 0xcac88484, Data2: 0x7515, Data3: 0x4c03, Data4: [8]byte{0x82, 0xe6, 0x71, 0xa8, 0x7a, 0xba, 0xc3, 0x61}}
	instance := "SWD\\Wintun\\" + generateGUIDByDeviceName(name).String()
	paths, err := windows.CM_Get_Device_Interface_List(instance, &netClass, windows.CM_GET_DEVICE_INTERFACE_LIST_PRESENT)
	if err != nil {
		return nil, err
	}
	if len(paths) != 1 {
		return nil, os.ErrNotExist
	}
	path, err := windows.UTF16PtrFromString(paths[0])
	if err != nil {
		return nil, err
	}
	var r ringRegistration
	r.device, err = windows.CreateFile(path, windows.GENERIC_READ|windows.GENERIC_WRITE,
		windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE, nil, windows.OPEN_EXISTING, 0, 0)
	if err != nil {
		return nil, err
	}
	defer func() {
		if err != nil {
			r.close()
		}
	}()
	r.handles[section], err = windows.CreateFileMapping(windows.InvalidHandle, nil, windows.PAGE_READWRITE, 0, uint32(unsafe.Sizeof(ringPair{})), nil)
	if err != nil {
		return nil, err
	}
	r.view, err = r.handles.mapView()
	if err != nil {
		return nil, err
	}

	// TUN_REGISTER_RINGS uses native pointer alignment on both x64 and ARM64.
	var descriptors [2]struct {
		size    uint32
		address uintptr
		event   windows.Handle
	}
	for i, ring := range []*packetRing{&r.view.send, &r.view.receive} {
		r.handles[i], err = windows.CreateEvent(nil, 0, 0, nil)
		if err != nil {
			return nil, err
		}
		descriptors[i].size = uint32(unsafe.Sizeof(packetRing{}))
		descriptors[i].address = uintptr(unsafe.Pointer(ring))
		descriptors[i].event = r.handles[i]
	}
	var returned uint32
	err = windows.DeviceIoControl(r.device, registerRingIOCTL, (*byte)(unsafe.Pointer(&descriptors)),
		uint32(unsafe.Sizeof(descriptors)), nil, 0, &returned, nil)
	if err != nil {
		return nil, err
	}
	return &r, nil
}

func (r *ringRegistration) share(conn io.ReadWriter, child windows.Handle) error {
	access := [3]uint32{
		section:      windows.FILE_MAP_READ | windows.FILE_MAP_WRITE,
		sendReady:    windows.SYNCHRONIZE | windows.EVENT_MODIFY_STATE,
		receiveReady: windows.EVENT_MODIFY_STATE,
	}
	for i, local := range r.handles {
		// A slow adapter setup may outlive the core's timeout. Confirm
		// receipt of the events before duplicating the large mapping.
		if i == section {
			var ack [1]byte
			if _, err := io.ReadFull(conn, ack[:]); err != nil {
				return err
			}
			if ack[0] != 1 {
				return os.ErrInvalid
			}
		}
		var remote windows.Handle
		if err := windows.DuplicateHandle(windows.CurrentProcess(), local, child, &remote, access[i], false, 0); err != nil {
			return err
		}
		if err := binary.Write(conn, binary.LittleEndian, uint64(remote)); err != nil {
			return err
		}
	}
	return nil
}
