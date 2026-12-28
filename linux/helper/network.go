package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"net/netip"
	"os"
	"time"

	"github.com/godbus/dbus/v5"
	"github.com/vishvananda/netlink"
	"go4.org/netipx"
	"golang.org/x/sys/unix"
)

// This is all the helper accepts from the client. Never take commands,
// executable paths, controller credentials or a profile from the session.
type settings struct {
	Addresses []netip.Prefix
	Routes    []netip.Prefix
	Exclude   []netip.Prefix
	MTU       int
	AutoRoute bool
	Strict    bool
	DNS       bool
	GSO       bool
}

const (
	device   = "clashy%d"
	journal  = "/run/clashy-tun.rules"
	priority = 9000
	protocol = 198
)

type tunnel struct {
	settings
	link   netlink.Link
	fd     *int // nil until opened, since descriptor 0 is valid
	routes []netip.Prefix
	rules  []*netlink.Rule
}

func (s settings) validate() error {
	if s.MTU < 68 || s.MTU > 65535 || len(s.Addresses) == 0 || len(s.Addresses) > 16 ||
		len(s.Routes)+len(s.Exclude) > 256 {
		return errors.New("invalid TUN MTU or number of network ranges")
	}
	for _, p := range s.Addresses {
		if !p.Addr().IsGlobalUnicast() || p.Addr().Is4In6() || p.Bits() == 0 ||
			(p.Addr().Is6() && s.MTU < 1280) {
			return fmt.Errorf("invalid TUN address or MTU for %s", p)
		}
	}
	for _, group := range [][]netip.Prefix{s.Routes, s.Exclude} {
		for _, p := range group {
			if !p.IsValid() || p.Addr().Is4In6() {
				return errors.New("invalid TUN route")
			}
		}
	}
	return nil
}

func asNet(p netip.Prefix) *net.IPNet {
	return &net.IPNet{IP: p.Addr().AsSlice(), Mask: net.CIDRMask(p.Bits(), p.Addr().BitLen())}
}

func (t *tunnel) prepare() error {
	if err := t.validate(); err != nil {
		return err
	}
	fd, err := unix.Open("/dev/net/tun", unix.O_RDWR|unix.O_NONBLOCK|unix.O_CLOEXEC, 0)
	if err != nil {
		return err
	}
	// Only the core handles packets. Wrapping this nonblocking descriptor
	// in os.File would also register it with the helper's Go poller.
	t.fd = &fd
	ifr, err := unix.NewIfreq(device)
	if err != nil {
		return err
	}
	flags := uint16(unix.IFF_TUN | unix.IFF_NO_PI | unix.IFF_TUN_EXCL)
	if t.GSO {
		flags |= unix.IFF_VNET_HDR
	}
	ifr.SetUint16(flags)
	if err = unix.IoctlIfreq(fd, unix.TUNSETIFF, ifr); err != nil {
		return err
	}
	t.link, err = netlink.LinkByName(ifr.Name())
	if err != nil {
		return err
	}
	if err = netlink.LinkSetMTU(t.link, t.MTU); err != nil {
		return err
	}
	for _, address := range t.Addresses {
		// Never insert a subscription's network as a connected main-table route.
		addr := netlink.Addr{IPNet: asNet(address), Flags: unix.IFA_F_NOPREFIXROUTE | unix.IFA_F_NODAD}
		if err = netlink.AddrAdd(t.link, &addr); err != nil {
			return err
		}
	}
	if err = netlink.LinkSetUp(t.link); err != nil {
		return err
	}
	if !t.AutoRoute {
		return nil
	}
	return t.plan()
}

// Give this tunnel its own routing table. Look up local subnet routes before
// the tunnel, and match locally generated packets with an unset source or a
// tunnel source. The core's outgoing sockets use the physical interface.
func (t *tunnel) plan() error {
	table := 100000 + t.link.Attrs().Index
	existing, err := netlink.RouteListFiltered(netlink.FAMILY_ALL, &netlink.Route{Table: table}, netlink.RT_FILTER_TABLE)
	if err != nil {
		return err
	}
	if len(existing) != 0 {
		return errors.New("TUN routing table is already in use")
	}
	var ranges netipx.IPSetBuilder
	for _, family := range []int{unix.AF_INET, unix.AF_INET6} {
		existing, err := netlink.RuleList(family)
		if err != nil {
			return err
		}
		for _, r := range existing {
			if r.Table == table || (r.Priority >= priority && r.Priority <= priority+4) {
				return fmt.Errorf("routing policy conflict at rule %d", r.Priority)
			}
		}
		rule := func(index int) *netlink.Rule {
			r := netlink.NewRule()
			r.Family, r.Protocol, r.Priority = family, protocol, priority+index
			t.rules = append(t.rules, r)
			return r
		}
		zero := netip.IPv4Unspecified()
		if family == unix.AF_INET6 {
			zero = netip.IPv6Unspecified()
		}
		var addresses []netip.Prefix
		for _, p := range t.Addresses {
			if p.Addr().Is4() == zero.Is4() {
				addresses = append(addresses, p.Masked())
			}
		}
		if len(addresses) == 0 {
			if t.Strict {
				rule(0).Type = unix.FR_ACT_UNREACHABLE
			}
			continue
		}
		found := false
		for _, p := range t.Routes {
			if p.Addr().Is4() == zero.Is4() {
				ranges.AddPrefix(p)
				found = true
			}
		}
		if !found {
			ranges.AddPrefix(netip.PrefixFrom(zero, 0))
		}
		main := rule(0)
		main.Table, main.SuppressPrefixlen = unix.RT_TABLE_MAIN, 0
		main.Invert, main.Dport = true, netlink.NewRulePortRange(53, 53)
		if zero.Is4() {
			addresses = append(addresses, netip.PrefixFrom(zero, 32))
		}
		for _, p := range addresses {
			r := rule(1)
			r.Table, r.IifName, r.Src = table, "lo", asNet(p)
		}
		if zero.Is6() {
			// Linux IPv6 source rules only match after a source is chosen.
			// Skip both halves of the bound address space and route the rest.
			for _, first := range []byte{0, 128} {
				r := rule(2)
				r.Src = asNet(netip.PrefixFrom(netip.AddrFrom16([16]byte{first}), 1))
				r.Goto = priority + 4
			}
			r := rule(3)
			r.Table, r.IifName = table, "lo"
			rule(4).Type = unix.FR_ACT_NOP
		}
	}
	for _, p := range t.Exclude {
		ranges.RemovePrefix(p)
	}
	set, err := ranges.IPSet()
	if err != nil {
		return err
	}
	t.routes = set.Prefixes()
	if len(t.routes) > 4096 {
		return errors.New("too many TUN routes after exclusions")
	}
	return nil
}

func (t *tunnel) commit(bus *dbus.Conn) error {
	index := t.link.Attrs().Index
	// The System and Mixed stacks use the peer address for their TCP
	// loopback. It must be reachable even with a single destination route.
	for _, p := range t.Addresses {
		peer := p.Addr().Next()
		if p.Contains(peer) {
			route := netlink.Route{Dst: asNet(netip.PrefixFrom(peer, peer.BitLen())), LinkIndex: index,
				Protocol: protocol, Scope: netlink.SCOPE_LINK}
			if err := netlink.RouteAdd(&route); err != nil {
				return err
			}
		}
	}
	for _, p := range t.routes {
		route := netlink.Route{Dst: asNet(p), LinkIndex: index, Table: 100000 + index, Protocol: protocol, Scope: netlink.SCOPE_LINK}
		if err := netlink.RouteAdd(&route); err != nil {
			return err
		}
	}
	if len(t.rules) > 0 {
		// TUN routes vanish with the last descriptor. Policy rules survive a
		// crash, so record their exact selectors before installing any of them.
		data, err := json.Marshal(t.rules)
		if err != nil {
			return err
		}
		if err = os.WriteFile(journal+".new", data, 0600); err != nil {
			return err
		}
		if err = os.Rename(journal+".new", journal); err != nil {
			return err
		}
		for _, r := range t.rules {
			if err = netlink.RuleAdd(r); err != nil {
				return err
			}
		}
	}
	if t.DNS {
		return t.setDNS(bus)
	}
	return nil
}

func (t *tunnel) setDNS(bus *dbus.Conn) error {
	// resolved discards per-link state when this ephemeral device goes away.
	// Do not alter resolv.conf or any other device's settings.
	type server struct {
		Family  int32
		Address []byte
	}
	var servers []server
	for _, p := range t.Addresses {
		ip := p.Addr().Next()
		if !p.Contains(ip) {
			continue
		}
		family := int32(unix.AF_INET)
		if ip.Is6() {
			family = unix.AF_INET6
		}
		servers = append(servers, server{family, ip.AsSlice()})
	}
	if len(servers) == 0 {
		return errors.New("no TUN DNS server address")
	}
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	resolver := bus.Object("org.freedesktop.resolve1", "/org/freedesktop/resolve1")
	set := func(method string, value any) error {
		call := resolver.CallWithContext(ctx, "org.freedesktop.resolve1.Manager.SetLink"+method, 0,
			int32(t.link.Attrs().Index), value)
		if call.Err != nil {
			return fmt.Errorf("could not configure TUN DNS with systemd-resolved: %w", call.Err)
		}
		return nil
	}
	if err := set("DNS", servers); err != nil {
		return err
	}
	if err := set("Domains", []struct {
		Domain    string
		RouteOnly bool
	}{{".", true}}); err != nil {
		return err
	}
	return set("DefaultRoute", true)
}

func repair() error {
	data, err := os.ReadFile(journal)
	if errors.Is(err, os.ErrNotExist) {
		return nil
	}
	if err != nil {
		return err
	}
	var rules []netlink.Rule
	if err = json.Unmarshal(data, &rules); err != nil {
		return err
	}
	var failures error
	for i := len(rules) - 1; i >= 0; i-- {
		err = netlink.RuleDel(&rules[i])
		if err != nil && !errors.Is(err, unix.ENOENT) && !errors.Is(err, unix.ESRCH) {
			failures = errors.Join(failures, err)
		}
	}
	if failures != nil {
		return failures
	}
	return os.Remove(journal)
}
