// SPDX-License-Identifier: BSD-2-Clause-Patent
// Private, cable-only Ethernet link. No forwarding or default route.
#include <sys/param.h>
#include <sys/socket.h>
#include <sys/sockio.h>
#include <sys/kpi_mbuf.h>
#include <sys/kpi_socket.h>
#include <net/if.h>
#include <net/if_types.h>
#include <net/if_ether.h>
#include <netinet/in.h>
#include <netinet/in_var.h>
#include <libkern/libkern.h>

extern void rothkoHex32(const char *, uint32_t);
int rothkoNetStart(void);
void rothkoNetInput(const uint8_t *, unsigned);
unsigned rothkoNetOutput(uint8_t *);
void rothkoNetStop(void);

enum { slots = 32, max_frame = 1514 };
static struct {
    unsigned len;
    uint8_t data[max_frame];
} queue[slots];
static unsigned head, tail, busy, drops, inputs, outputs, enabled;
static ifnet_t link_if;

static errno_t transmit(ifnet_t ifp, mbuf_t m)
{
    (void)ifp;
    size_t len = mbuf_pkthdr_len(m);
    errno_t error = ENOBUFS;
    if (__atomic_load_n(&enabled, __ATOMIC_ACQUIRE) && len >= 14 && len <= max_frame &&
        !__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) {
        unsigned i = __atomic_load_n(&head, __ATOMIC_RELAXED);
        unsigned next = (i + 1) % slots;
        if (next != __atomic_load_n(&tail, __ATOMIC_ACQUIRE) &&
            !mbuf_copydata(m, 0, len, queue[i].data)) {
            queue[i].len = (unsigned)len;
            __atomic_store_n(&head, next, __ATOMIC_RELEASE);
            error = 0;
        }
        __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
    }
    if (error) __atomic_add_fetch(&drops, 1, __ATOMIC_RELAXED);
    mbuf_freem(m);
    return error;
}

static errno_t configure(ifnet_t ifp, unsigned long cmd, void *data)
{
    switch (cmd) {
    case SIOCSIFADDR: return ifnet_set_flags(ifp, IFF_UP, IFF_UP);
    case SIOCSIFFLAGS: case SIOCADDMULTI: case SIOCDELMULTI: return 0;
    default: return ether_ioctl(ifp, (uint32_t)cmd, data);
    }
}

int rothkoNetStart(void)
{
    static const uint8_t mac[] = {2, 0x4b, 0x37, 0x30, 0x55, 2};
    static const uint8_t broadcast[6] = {255,255,255,255,255,255};
    struct ifnet_init_params init = {
        .name = "kue", .unit = 0, .family = IFNET_FAMILY_ETHERNET, .type = IFT_ETHER,
        .output = transmit, .demux = ether_demux, .add_proto = ether_add_proto,
        .del_proto = ether_del_proto, .check_multi = ether_check_multi,
        .framer = ether_frameout, .ioctl = configure,
        .broadcast_addr = broadcast, .broadcast_len = 6
    };
    int e = ifnet_allocate(&init, &link_if);
    if (e) return 0x10000 | e;
    unsigned flags = IFF_BROADCAST | IFF_SIMPLEX | IFF_MULTICAST | IFF_RUNNING;
    ifnet_set_flags(link_if, flags, flags);
    ifnet_set_mtu(link_if, 1500);
    ifnet_set_hdrlen(link_if, 14);
    ifnet_set_addrlen(link_if, 6);
    e = ifnet_attach(link_if, NULL);
    if (e) {
        ifnet_release(link_if);
        link_if = NULL;
        return 0x20000 | e;
    }
    e = ifnet_set_lladdr(link_if, mac, 6);
    if (e) return 0x30000 | e;
    socket_t so = NULL;
    e = sock_socket(AF_INET, SOCK_DGRAM, 0, NULL, NULL, &so);
    if (e) return 0x40000 | e;
    struct in_aliasreq req = { .ifra_name = "kue0" };
    req.ifra_addr.sin_len = sizeof(struct sockaddr_in);
    req.ifra_addr.sin_family = AF_INET;
    req.ifra_addr.sin_addr.s_addr = htonl(IN_LINKLOCALNETNUM | (mac[4] << 8) | mac[5]);
    req.ifra_mask.sin_len = sizeof(struct sockaddr_in);
    req.ifra_mask.sin_addr.s_addr = htonl(IN_CLASSB_NET);
    __atomic_store_n(&enabled, 1, __ATOMIC_RELEASE);
    e = sock_ioctl(so, SIOCAIFADDR, &req);
    sock_close(so);
    if (e) return 0x50000 | e;
    return ifnet_set_flags(link_if, IFF_UP | IFF_RUNNING, IFF_UP | IFF_RUNNING);
}

void rothkoNetInput(const uint8_t *frame, unsigned n)
{
    if (!link_if || n < 14 || n > max_frame) return;
    mbuf_t m = NULL;
    unsigned chunks = 1;
    if (mbuf_allocpacket(MBUF_DONTWAIT, n + 2, &chunks, &m)) return;
    // Two spare bytes keep the IP header naturally aligned.
    mbuf_setlen(m, n + 2);
    mbuf_pkthdr_setlen(m, n + 2);
    uint8_t *eth = (uint8_t *)mbuf_data(m) + 2;
    memcpy(eth, frame, n);
    mbuf_pkthdr_setrcvif(m, link_if);
    mbuf_pkthdr_setheader(m, eth);
    mbuf_adj(m, 16);
    struct ifnet_stat_increment_param stats = { .packets_in = 1, .bytes_in = n };
    if (!ifnet_input(link_if, m, &stats)) ++inputs;
}

unsigned rothkoNetOutput(uint8_t *frame)
{
    unsigned i = __atomic_load_n(&tail, __ATOMIC_RELAXED);
    if (i == __atomic_load_n(&head, __ATOMIC_ACQUIRE)) return 0;
    unsigned n = queue[i].len;
    memcpy(frame, queue[i].data, n);
    __atomic_store_n(&tail, (i + 1) % slots, __ATOMIC_RELEASE);
    ++outputs;
    return n;
}

void rothkoNetStop(void)
{
    __atomic_store_n(&enabled, 0, __ATOMIC_RELEASE);
    rothkoHex32("NIN", inputs);
    rothkoHex32("NOU", outputs);
    rothkoHex32("NDR", __atomic_load_n(&drops, __ATOMIC_RELAXED));
}
