// Core side of the Wintun session. The pipe signals teardown only.
// Packets travel between this process and the driver via the two rings.
package tun

import (
	"encoding/binary"
	"net"
	"os"
	"sync"
	"sync/atomic"

	"github.com/metacubex/gvisor/pkg/tcpip/stack"
	"golang.org/x/sys/windows"
)

type sharedTun struct {
	conn            net.Conn
	handles         ringHandles
	rings           *ringPair
	mtuBytes        uint32
	closed          atomic.Bool
	closeOnce       sync.Once
	readMu, writeMu sync.Mutex
	nextHead        uint32
	release         func()
}

func newSharedTun(c net.Conn, handles ringHandles, view *ringPair, mtu uint32) *sharedTun {
	t := &sharedTun{conn: c, handles: handles, rings: view, mtuBytes: mtu}
	// readMu permits exactly one outstanding packet, so all four stacks
	// can reuse one release callback without allocating per packet.
	t.release = func() {
		t.rings.send.head.Store(t.nextHead)
		t.readMu.Unlock()
	}
	go func() {
		var end [1]byte
		_, _ = c.Read(end[:])
		t.Close()
	}()
	return t
}

func (t *sharedTun) mtu() uint32 { return t.mtuBytes }
func (t *sharedTun) NewEndpoint() (stack.LinkEndpoint, stack.NICOptions, error) {
	return &WintunEndpoint{tun: t}, stack.NICOptions{}, nil
}
func (t *sharedTun) WritePacket(pkt *stack.PacketBuffer) (int, error) {
	return t.write(pkt.AsSlices())
}

func (t *sharedTun) Close() error {
	t.closeOnce.Do(func() {
		t.closed.Store(true)
		t.conn.Close()
		windows.SetEvent(t.handles[sendReady])
		// System and Mixed may write while holding a borrowed input packet.
		// Wait for its release before taking the writer lock.
		t.readMu.Lock()
		defer t.readMu.Unlock()
		t.writeMu.Lock()
		defer t.writeMu.Unlock()
		t.rings.unmap()
		t.handles.close()
	})
	return nil
}

func (t *sharedTun) Read(b []byte) (int, error) {
	packet, release, err := t.ReadPacket()
	if err != nil {
		return 0, err
	}
	n := copy(b, packet)
	release()
	return n, nil
}

func (t *sharedTun) ReadFunc(block func([]byte)) error {
	packet, release, err := t.ReadPacket()
	if err != nil {
		return err
	}
	defer release()
	block(packet)
	return nil
}

// sing-tun consumes one borrowed packet at a time. Publishing head returns its
// storage to the driver. Never expose padding or bytes from the next packet.
func (t *sharedTun) ReadPacket() ([]byte, func(), error) {
	t.readMu.Lock()
	for !t.closed.Load() {
		r := &t.rings.send
		head, tail := r.head.Load(), r.tail.Load()
		if head >= ringCapacity || tail >= ringCapacity || (head|tail)&3 != 0 {
			break // Wintun marks a disconnected ring with UINT32_MAX.
		}
		if head == tail {
			if _, err := windows.WaitForSingleObject(t.handles[sendReady], windows.INFINITE); err != nil {
				break
			}
			continue
		}
		n := binary.LittleEndian.Uint32(r.data[head:])
		size := packetSize(n)
		if n == 0 || n > maxPayload || size > (tail-head)&(ringCapacity-1) {
			break
		}
		t.nextHead = (head + size) & (ringCapacity - 1)
		return r.data[head+4 : head+4+n : head+4+n], t.release, nil
	}
	t.readMu.Unlock()
	t.conn.Close()
	return nil, nil, os.ErrClosed
}

func packetSize(n uint32) uint32 { return (4 + n + 3) &^ 3 }

func (t *sharedTun) Write(b []byte) (int, error) { return t.write([][]byte{b}) }

func (t *sharedTun) write(parts [][]byte) (int, error) {
	var n int
	for _, part := range parts {
		if len(part) > maxPayload-n {
			return 0, os.ErrInvalid
		}
		n += len(part)
	}
	if n == 0 {
		return 0, os.ErrInvalid
	}
	t.writeMu.Lock()
	defer t.writeMu.Unlock()
	if t.closed.Load() {
		return 0, os.ErrClosed
	}
	r := &t.rings.receive
	head, tail := r.head.Load(), r.tail.Load()
	if head >= ringCapacity || tail >= ringCapacity || (head|tail)&3 != 0 {
		t.conn.Close()
		return 0, os.ErrClosed
	}
	size := packetSize(uint32(n))
	if size > (head-tail-4)&(ringCapacity-1) {
		return 0, nil // Match NativeTun's drop policy on ring exhaustion.
	}
	binary.LittleEndian.PutUint32(r.data[tail:], uint32(n))
	dst := r.data[tail+4:]
	for _, part := range parts {
		dst = dst[copy(dst, part):]
	}
	// Publish the entire packet before checking whether the driver sleeps.
	r.tail.Store((tail + size) & (ringCapacity - 1))
	if r.alertable.Load() != 0 {
		if err := windows.SetEvent(t.handles[receiveReady]); err != nil {
			t.conn.Close()
			return 0, err
		}
	}
	return n, nil
}
