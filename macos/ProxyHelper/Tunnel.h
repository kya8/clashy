#pragma once
#include <arpa/inet.h>
#include <errno.h>
#include <stddef.h>
#include <string.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/if_dl.h>
#include <net/if_utun.h>
#include <net/route.h>
#include <netinet6/in6_var.h>
#include <sys/ioctl.h>
#include <sys/kern_control.h>
#include <sys/sys_domain.h>
#include <unistd.h>

// The caller owns the returned socket. Always let the kernel allocate a new
// interface instead of accepting an existing device name from the client.
static inline int open_tunnel(char *name) {
    int fd = socket(PF_SYSTEM, SOCK_DGRAM, SYSPROTO_CONTROL);
    if (fd < 0) return -1;
    struct ctl_info info = {.ctl_name = UTUN_CONTROL_NAME};
    struct sockaddr_ctl address = {
        .sc_len = sizeof(address), .sc_family = AF_SYSTEM, .ss_sysaddr = AF_SYS_CONTROL
    };
    socklen_t size = IFNAMSIZ;
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 && ioctl(fd, CTLIOCGINFO, &info) == 0) {
        address.sc_id = info.ctl_id;
        if (connect(fd, (struct sockaddr *)&address, sizeof(address)) == 0 &&
            getsockopt(fd, SYSPROTO_CONTROL, UTUN_OPT_IFNAME, name, &size) == 0) return fd;
    }
    int error = errno;
    close(fd);
    errno = error;
    return -1;
}

static inline int set_tunnel_mtu(int fd, const char *name, int mtu) {
    struct ifreq request = {0};
    strlcpy(request.ifr_name, name, IFNAMSIZ);
    request.ifr_mtu = mtu;
    if (ioctl(fd, SIOCSIFMTU, &request) || ioctl(fd, SIOCGIFMTU, &request)) return errno;
    if (request.ifr_mtu != mtu) return EINVAL;
    if (ioctl(fd, SIOCGIFFLAGS, &request)) return errno;
    request.ifr_flags |= IFF_UP;
    return ioctl(fd, SIOCSIFFLAGS, &request) == 0 ? 0 : errno;
}

static inline int set_tunnel_ipv4(int fd, const char *name, const uint8_t *bytes, const uint8_t *mask) {
    struct ifaliasreq request = {0};
    strlcpy(request.ifra_name, name, IFNAMSIZ);
    struct sockaddr_in address = {.sin_len = sizeof(address), .sin_family = AF_INET};
    memcpy(&address.sin_addr, bytes, 4);
    memcpy(&request.ifra_addr, &address, sizeof(address));
    memcpy(&request.ifra_broadaddr, &address, sizeof(address));
    memcpy(&address.sin_addr, mask, 4);
    memcpy(&request.ifra_mask, &address, sizeof(address));
    return ioctl(fd, SIOCAIFADDR, &request) == 0 ? 0 : errno;
}

static inline int set_tunnel_ipv6(int fd, const char *name, const uint8_t *bytes, const uint8_t *mask) {
    struct in6_aliasreq request = {0};
    strlcpy(request.ifra_name, name, IFNAMSIZ);
    request.ifra_addr.sin6_len = sizeof(struct sockaddr_in6);
    request.ifra_addr.sin6_family = AF_INET6;
    request.ifra_prefixmask = request.ifra_addr;
    memcpy(&request.ifra_addr.sin6_addr, bytes, 16);
    memcpy(&request.ifra_prefixmask.sin6_addr, mask, 16);
    request.ifra_flags = IN6_IFF_NODAD | IN6_IFF_SECURED;
    request.ifra_lifetime.ia6t_vltime = UINT32_MAX;
    request.ifra_lifetime.ia6t_pltime = UINT32_MAX;
    return ioctl(fd, SIOCAIFADDR_IN6, &request) == 0 ? 0 : errno;
}

// Install only interface routes, never replace an existing entry. Binding
// directly to the new utun also ties route lifetime to its final descriptor.
static inline int add_tunnel_route(int fd, unsigned index, const char *name, int family,
                                   const uint8_t *destination, const uint8_t *mask, int sequence) {
    struct {
        struct rt_msghdr header;
        uint8_t data[2 * sizeof(struct sockaddr_in6) + sizeof(struct sockaddr_dl)];
    } message = {0};
    struct rt_msghdr *header = &message.header;
    header->rtm_version = RTM_VERSION;
    header->rtm_type = RTM_ADD;
    size_t length = family == AF_INET ? 4 : 16;
    int host = 1;
    for (size_t i = 0; i < length; ++i) host &= mask[i] == 0xff;
    header->rtm_flags = RTF_UP | RTF_STATIC | (host ? RTF_HOST : 0);
    header->rtm_index = index;
    header->rtm_addrs = RTA_DST | RTA_GATEWAY | (host ? 0 : RTA_NETMASK);
    header->rtm_seq = sequence;
    struct sockaddr_dl link = {.sdl_len = sizeof(link), .sdl_family = AF_LINK, .sdl_index = index};
    link.sdl_nlen = strlcpy(link.sdl_data, name, sizeof(link.sdl_data));
    if (link.sdl_nlen >= sizeof(link.sdl_data)) return EINVAL;
    size_t size = family == AF_INET ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6);
    size_t offset = family == AF_INET ? offsetof(struct sockaddr_in, sin_addr) : offsetof(struct sockaddr_in6, sin6_addr);
    uint8_t *dst = message.data;
    uint8_t *netmask = dst + size + sizeof(link);
    dst[0] = netmask[0] = size;
    dst[1] = netmask[1] = family;
    memcpy(dst + offset, destination, length);
    memcpy(dst + size, &link, sizeof(link));
    memcpy(netmask + offset, mask, length);
    header->rtm_msglen = sizeof(*header) + (host ? size : 2 * size) + sizeof(link);
    return write(fd, &message, header->rtm_msglen) == header->rtm_msglen ? 0 : errno;
}

// Consume one kernel event. A route or address vanishing from this specific
// interface invalidates the tunnel even if the proxy controller still replies.
static inline int tunnel_event(int fd, unsigned index) {
    union {
        struct rt_msghdr route;
        struct if_msghdr interface;
        struct ifa_msghdr address;
        char bytes[2048];
    } message;
    ssize_t size = recv(fd, &message, sizeof(message), MSG_DONTWAIT);
    if (size < 0) return errno == EAGAIN ? 0 : -1;
    if (size < 4) return -1;
    switch (message.route.rtm_type) {
        case RTM_IFINFO:
            if (size >= sizeof(message.interface) && message.interface.ifm_index == index &&
                !(message.interface.ifm_flags & IFF_UP)) return -1;
            break;
        case RTM_DELADDR:
            if (size >= sizeof(message.address) && message.address.ifam_index == index) return -1;
            break;
        case RTM_DELETE:
            if (size >= sizeof(message.route) && message.route.rtm_index == index &&
                (message.route.rtm_flags & RTF_STATIC) && !(message.route.rtm_flags & RTF_WASCLONED)) return -1;
            break;
    }
    return 1;
}
