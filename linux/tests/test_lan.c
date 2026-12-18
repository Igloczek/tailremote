#include "tr_lan.h"
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "failed: %s\n", #x); return 1; } } while (0)

static struct ifaddrs links[10];
static struct sockaddr_in addresses[10], mask;
static struct sockaddr_in6 addr6, mask6;

int __wrap_access(const char *path, int mode) {
    (void)mode;
    return strcmp(path, "/sys/class/net/wlan0/device") && strcmp(path, "/sys/class/net/eth0/device") ? -1 : 0;
}
int __wrap_getifaddrs(struct ifaddrs **out) { *out = links; return 0; }
void __wrap_freeifaddrs(struct ifaddrs *list) { (void)list; }

int main(void) {
    const char *ips[] = {"10.0.0.1", "172.20.1.1", "172.32.0.1", "100.72.1.1",
                         "192.168.3.2", "10.0.0.1", "192.168.1.3", "172.16.0.2", "10.2.0.5"};
    mask.sin_family = AF_INET;
    mask.sin_addr.s_addr = htonl(0xffffff00);
    for (size_t i = 0; i < 9; ++i) {
        addresses[i].sin_family = AF_INET;
        CHECK(inet_pton(AF_INET, ips[i], &addresses[i].sin_addr) == 1);
        links[i].ifa_flags = IFF_UP | IFF_RUNNING | IFF_BROADCAST;
        links[i].ifa_name = "eth0";
        links[i].ifa_addr = (struct sockaddr *)&addresses[i];
        links[i].ifa_netmask = (struct sockaddr *)&mask;
        links[i].ifa_next = links + i + 1;
    }
    links[1].ifa_name = "docker0";
    links[4].ifa_flags |= IFF_POINTOPOINT;
    links[6].ifa_name = "wlan0";
    links[8].ifa_flags = 0;
    addr6.sin6_family = mask6.sin6_family = AF_INET6;
    CHECK(inet_pton(AF_INET6, "2001:db8::1", &addr6.sin6_addr) == 1);
    memset(&mask6.sin6_addr, 0xff, 8);
    links[9] = links[6];
    links[9].ifa_next = NULL;
    links[9].ifa_addr = (struct sockaddr *)&addr6;
    links[9].ifa_netmask = (struct sockaddr *)&mask6;
    uint16_t low, high;
    CHECK(tr_lan_port_range("49190-49205", &low, &high) && low == 49190 && high == 49205);
    CHECK(tr_lan_port_range("1024-65535", &low, &high));
    CHECK(tr_lan_port_range("2048-2048", &low, &high));
    const char *bad[] = { "", "-1", "1-2000", "1024-65536", "5000-1024", "5000", " 1024-2048",
                          "1024-2048 ", "+1024-2048", "5000--5001", "99999999999-65535" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i)
        CHECK(!tr_lan_port_range(bad[i], &low, &high));
    char out[8][64];
    CHECK(tr_lan_candidates("", out, 8) == 3);
    CHECK(!strcmp(out[0], ips[0]) && !strcmp(out[1], ips[6]) && !strcmp(out[2], ips[7]));
    CHECK(tr_lan_candidates("192.168.1.25:41641", out, 8) == 3 && !strcmp(out[0], ips[6]));
    CHECK(tr_lan_candidates("[2001:db8::3]:1234", out, 1) == 1 && !strcmp(out[0], ips[6]));
    CHECK(tr_lan_candidates("192.168.0.2:1999", out, 8) == 3 && !strcmp(out[0], ips[0]));
    CHECK(tr_lan_candidates("[invalid", out, 8) == 3);
    return 0;
}
