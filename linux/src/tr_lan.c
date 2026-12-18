#include "tr_lan.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static bool physical_link(const struct ifaddrs *it) {
    unsigned flags = it->ifa_flags;
    if (!(flags & IFF_UP) || !(flags & IFF_RUNNING) || !(flags & IFF_BROADCAST) ||
        (flags & (IFF_LOOPBACK | IFF_POINTOPOINT))) return false;
    /* Virtual bridges, containers, and tunnel interfaces have no backing device. */
    char path[64];
    int n = snprintf(path, sizeof(path), "/sys/class/net/%s/device", it->ifa_name);
    return n > 0 && (size_t)n < sizeof(path) && access(path, F_OK) == 0;
}

static bool private_v4(const struct sockaddr_in *addr) {
    uint32_t v = ntohl(addr->sin_addr.s_addr);
    return (v >> 24) == 10 || (v >> 20) == 0xac1 || (v >> 16) == 0xc0a8;
}

/* Match IPv6 endpoints as well: Tailscale may use IPv6 on a dual-stack LAN
 * even though the Linux host advertises IPv4 ICE candidates. */
static const char *preferred_link(const struct ifaddrs *all, const char *endpoint) {
    if (!endpoint || !*endpoint) return NULL;
    const bool v6 = *endpoint == '[';
    const char *start = endpoint + v6;
    const char *end = strchr(start, v6 ? ']' : ':');
    char ip[INET6_ADDRSTRLEN];
    if (!end || end == start || (size_t)(end - start) >= sizeof(ip)) return NULL;
    memcpy(ip, start, end - start);
    ip[end - start] = 0;
    int af = v6 ? AF_INET6 : AF_INET;
    unsigned char peer[16];
    if (inet_pton(af, ip, peer) != 1) return NULL;
    size_t offset = v6 ? offsetof(struct sockaddr_in6, sin6_addr) : offsetof(struct sockaddr_in, sin_addr);
    size_t len = v6 ? 16 : 4;
    for (const struct ifaddrs *it = all; it; it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != af || !it->ifa_netmask) continue;
        const unsigned char *addr = (const unsigned char *)it->ifa_addr + offset;
        const unsigned char *mask = (const unsigned char *)it->ifa_netmask + offset;
        size_t i = 0;
        while (i < len && !((addr[i] ^ peer[i]) & mask[i])) ++i;
        if (i == len && mask[0] && physical_link(it)) return it->ifa_name;
    }
    return NULL;
}

size_t tr_lan_candidates(const char *cur_addr, char out[][64], size_t capacity) {
    struct ifaddrs *all = NULL;
    if (!out || !capacity || getifaddrs(&all) != 0) return 0;
    const char *preferred = preferred_link(all, cur_addr);
    size_t n = 0;
    for (int pass = preferred ? 0 : 1; pass < 2; ++pass) {
        for (const struct ifaddrs *it = all; it && n < capacity; it = it->ifa_next) {
            if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET || !it->ifa_netmask) continue;
            if (preferred && (strcmp(preferred, it->ifa_name) == 0) != (pass == 0)) continue;
            const struct sockaddr_in *sin = (const struct sockaddr_in *)it->ifa_addr;
            if (!private_v4(sin) || !physical_link(it)) continue;
            if (!inet_ntop(AF_INET, &sin->sin_addr, out[n], 64)) continue;
            size_t j = 0;
            while (j < n && strcmp(out[n], out[j])) ++j;
            if (j == n) ++n;
        }
    }
    freeifaddrs(all);
    return n;
}

bool tr_lan_port_range(const char *text, uint16_t *low, uint16_t *high) {
    if (!text || !low || !high) return false;
    unsigned ports[2] = {0, 0};
    for (size_t i = 0; i < 2; ++i) {
        size_t digits = strspn(text, "0123456789");
        if (!digits || digits > 5) return false;
        for (size_t j = 0; j < digits; ++j) ports[i] = ports[i] * 10 + (text[j] - '0');
        if (ports[i] < 1024 || ports[i] > UINT16_MAX) return false;
        text += digits;
        if (i == 0 && *text++ != '-') return false;
    }
    if (*text || ports[0] > ports[1]) return false;
    *low = (uint16_t)ports[0];
    *high = (uint16_t)ports[1];
    return true;
}
