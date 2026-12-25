/*
 * korra-mdnsd — Lightweight native C mDNS / Bonjour (RFC 6762 & 6763) responder
 *
 * Advertises <hostname>.local (default: korraos.local) and DNS-SD services
 * (_https._tcp, _http._tcp, _ssh._tcp, _sftp-ssh._tcp, and _smb._tcp when active)
 * with per-interface IPv4 scoping via IP_PKTINFO (so wlan0 and br0 each receive
 * their own IPv4 address).
 *
 * Copyright (c) 2026 Ruslan K. (MIT License)
 */

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <ifaddrs.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MDNS_ADDR        "224.0.0.251"
#define MDNS_PORT        5353
#define MDNS_TTL         120
#define MAX_IFACES       16
#define MAX_PKT          1472

#define DNS_TYPE_A       1
#define DNS_TYPE_PTR     12
#define DNS_TYPE_TXT     16
#define DNS_TYPE_SRV     33
#define DNS_TYPE_ANY     255

#define DNS_CLASS_IN     1
#define DNS_CACHE_FLUSH  0x8001

typedef struct {
    int             ifindex;
    char            name[IFNAMSIZ];
    struct in_addr  addr;
    struct in_addr  netmask;
    bool            joined;
} iface_entry_t;

typedef struct {
    const char *svc_type;   /* e.g. "_https._tcp.local" */
    uint16_t    port;
    const char *txt;        /* single key=val or NULL */
    bool        check_smb;  /* only advertise when smbd is running */
} mdns_svc_t;

static const mdns_svc_t g_services[] = {
    { "_https._tcp.local",    443, "path=/",         false },
    { "_http._tcp.local",      80, "path=/",         false },
    { "_ssh._tcp.local",       22, NULL,             false },
    { "_sftp-ssh._tcp.local",  22, NULL,             false },
    { "_smb._tcp.local",      445, NULL,             true  },
};
#define NUM_SERVICES (sizeof(g_services) / sizeof(g_services[0]))

static volatile sig_atomic_t g_running = 1;
static char g_host[64] = "korraos";
static char g_fqdn[96] = "korraos.local";
static char g_instance[64] = "KorraOS";
static bool g_unicast_only = false;
static bool g_has_test_ip = false;
static struct in_addr g_test_ip;

static void handle_sig(int sig) {
    (void)sig;
    g_running = 0;
}

static bool is_smb_running(void) {
    static time_t s_last_chk = 0;
    static bool s_cached = false;
    time_t now = time(NULL);
    if (s_last_chk > 0 && now >= s_last_chk && (now - s_last_chk) < 5) return s_cached;
    s_last_chk = now;
    FILE *f = fopen("/run/samba/smbd.pid", "r");
    if (!f) f = fopen("/var/run/samba/smbd.pid", "r");
    if (!f) { s_cached = false; return false; }
    long pid = 0;
    if (fscanf(f, "%ld", &pid) != 1) pid = 0;
    fclose(f);
    s_cached = (pid > 1 && kill((pid_t)pid, 0) == 0);
    return s_cached;
}

static void load_hostname(const char *override) {
    char tmp[64] = "";
    if (override && override[0]) {
        snprintf(tmp, sizeof(tmp), "%s", override);
    } else {
        FILE *f = fopen("/etc/hostname", "r");
        if (f) {
            if (!fgets(tmp, sizeof(tmp), f)) tmp[0] = '\0';
            fclose(f);
        }
        if (!tmp[0]) (void)gethostname(tmp, sizeof(tmp) - 1);
    }
    /* Strip trailing whitespace and optional .local suffix */
    size_t n = strlen(tmp);
    while (n > 0 && (tmp[n - 1] == '\n' || tmp[n - 1] == '\r' || tmp[n - 1] == ' ' || tmp[n - 1] == '.'))
        tmp[--n] = '\0';
    if (n > 6 && strcasecmp(tmp + n - 6, ".local") == 0)
        tmp[n - 6] = '\0';
    /* Sanitize to DNS label chars */
    size_t j = 0;
    for (size_t i = 0; tmp[i] && j + 1 < sizeof(g_host); i++) {
        unsigned char c = (unsigned char)tmp[i];
        if (isalnum(c) || c == '-') g_host[j++] = (char)tolower(c);
    }
    if (j == 0) snprintf(g_host, sizeof(g_host), "korraos");
    else g_host[j] = '\0';
    snprintf(g_fqdn, sizeof(g_fqdn), "%s.local", g_host);
}

/* ---- DNS Wire Encoding / Decoding ---- */

static void put_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFF);
}

static void put_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xFF);
    p[2] = (uint8_t)((v >> 8) & 0xFF);
    p[3] = (uint8_t)(v & 0xFF);
}

static uint16_t get_u16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static int encode_name(uint8_t *buf, size_t cap, size_t off, const char *name) {
    const char *p = name;
    while (*p) {
        if (*p == '.') { p++; continue; }
        const char *dot = strchr(p, '.');
        size_t llen = dot ? (size_t)(dot - p) : strlen(p);
        if (llen == 0 || llen > 63 || off + 1 + llen + 1 > cap) return -1;
        buf[off++] = (uint8_t)llen;
        memcpy(buf + off, p, llen);
        off += llen;
        p = dot ? dot + 1 : p + llen;
    }
    if (off + 1 > cap) return -1;
    buf[off++] = 0;
    return (int)off;
}

/* Decode DNS name with RFC 1035 compression pointers; returns next offset after name or -1 */
static int decode_name(const uint8_t *pkt, size_t pkt_len, size_t off, char *out, size_t out_sz) {
    size_t pos = off;
    size_t ret_off = 0;
    bool jumped = false;
    size_t olen = 0;
    int jumps = 0;

    while (pos < pkt_len) {
        uint8_t len = pkt[pos];
        if (len == 0) {
            if (!jumped) ret_off = pos + 1;
            break;
        }
        if ((len & 0xC0) == 0xC0) {
            if (pos + 1 >= pkt_len || ++jumps > 16) return -1;
            size_t ptr = (size_t)(((len & 0x3F) << 8) | pkt[pos + 1]);
            if (ptr >= pkt_len) return -1;
            if (!jumped) { ret_off = pos + 2; jumped = true; }
            pos = ptr;
            continue;
        }
        if (len & 0xC0) return -1;
        pos++;
        if (pos + len > pkt_len) return -1;
        if (olen > 0 && olen + 1 < out_sz) out[olen++] = '.';
        if (olen + len >= out_sz) return -1;
        memcpy(out + olen, pkt + pos, len);
        olen += len;
        pos += len;
    }
    if (!jumped && ret_off == 0) return -1;
    out[olen] = '\0';
    return (int)ret_off;
}

typedef struct {
    uint8_t  buf[MAX_PKT];
    size_t   len;
    uint16_t ancount;
    uint16_t arcount;
} dns_pkt_t;

static void pkt_init_reply(dns_pkt_t *p, uint16_t txid) {
    memset(p->buf, 0, 12);
    put_u16(p->buf + 0, txid);
    put_u16(p->buf + 2, 0x8400); /* QR=1, AA=1 */
    p->len = 12;
    p->ancount = 0;
    p->arcount = 0;
}

static void pkt_finalize(dns_pkt_t *p) {
    put_u16(p->buf + 6, p->ancount);
    put_u16(p->buf + 10, p->arcount);
}

static bool pkt_add_rr_hdr(dns_pkt_t *p, const char *name, uint16_t rtype, uint16_t rclass,
                           uint32_t ttl, uint16_t rdlen, bool additional) {
    int next = encode_name(p->buf, sizeof(p->buf), p->len, name);
    if (next < 0 || (size_t)next + 10 + rdlen > sizeof(p->buf)) return false;
    size_t o = (size_t)next;
    put_u16(p->buf + o + 0, rtype);
    put_u16(p->buf + o + 2, rclass);
    put_u32(p->buf + o + 4, ttl);
    put_u16(p->buf + o + 8, rdlen);
    p->len = o + 10;
    if (additional) p->arcount++;
    else p->ancount++;
    return true;
}

static bool pkt_add_a(dns_pkt_t *p, const char *name, struct in_addr ip, uint32_t ttl, bool additional) {
    size_t save = p->len;
    uint16_t sa = p->ancount, sr = p->arcount;
    if (!pkt_add_rr_hdr(p, name, DNS_TYPE_A, DNS_CACHE_FLUSH, ttl, 4, additional)) {
        p->len = save; p->ancount = sa; p->arcount = sr; return false;
    }
    memcpy(p->buf + p->len, &ip.s_addr, 4);
    p->len += 4;
    return true;
}

static bool pkt_add_ptr(dns_pkt_t *p, const char *name, const char *target, uint16_t rclass,
                        uint32_t ttl, bool additional) {
    uint8_t tmp[256];
    int tlen = encode_name(tmp, sizeof(tmp), 0, target);
    if (tlen < 0) return false;
    size_t save = p->len;
    uint16_t sa = p->ancount, sr = p->arcount;
    if (!pkt_add_rr_hdr(p, name, DNS_TYPE_PTR, rclass, ttl, (uint16_t)tlen, additional)) {
        p->len = save; p->ancount = sa; p->arcount = sr; return false;
    }
    memcpy(p->buf + p->len, tmp, (size_t)tlen);
    p->len += (size_t)tlen;
    return true;
}

static bool pkt_add_srv(dns_pkt_t *p, const char *name, uint16_t port, const char *target,
                        uint32_t ttl, bool additional) {
    uint8_t tmp[256];
    int tlen = encode_name(tmp, sizeof(tmp), 0, target);
    if (tlen < 0) return false;
    size_t save = p->len;
    uint16_t sa = p->ancount, sr = p->arcount;
    if (!pkt_add_rr_hdr(p, name, DNS_TYPE_SRV, DNS_CACHE_FLUSH, ttl, (uint16_t)(6 + tlen), additional)) {
        p->len = save; p->ancount = sa; p->arcount = sr; return false;
    }
    put_u16(p->buf + p->len + 0, 0);    /* priority */
    put_u16(p->buf + p->len + 2, 0);    /* weight */
    put_u16(p->buf + p->len + 4, port);
    memcpy(p->buf + p->len + 6, tmp, (size_t)tlen);
    p->len += 6 + (size_t)tlen;
    return true;
}

static bool pkt_add_txt(dns_pkt_t *p, const char *name, const char *txt, uint32_t ttl, bool additional) {
    size_t tlen = txt ? strlen(txt) : 0;
    if (tlen > 255) tlen = 255;
    size_t rdlen = (tlen > 0) ? (1 + tlen) : 1;
    size_t save = p->len;
    uint16_t sa = p->ancount, sr = p->arcount;
    if (!pkt_add_rr_hdr(p, name, DNS_TYPE_TXT, DNS_CACHE_FLUSH, ttl, (uint16_t)rdlen, additional)) {
        p->len = save; p->ancount = sa; p->arcount = sr; return false;
    }
    if (tlen > 0) {
        p->buf[p->len++] = (uint8_t)tlen;
        memcpy(p->buf + p->len, txt, tlen);
        p->len += tlen;
    } else {
        p->buf[p->len++] = 0;
    }
    return true;
}

static void format_arpa(struct in_addr ip, char *out, size_t osz) {
    const uint8_t *b = (const uint8_t *)&ip.s_addr;
    snprintf(out, osz, "%u.%u.%u.%u.in-addr.arpa", b[3], b[2], b[1], b[0]);
}

/* ---- Interface Discovery & Multicast Membership ---- */

static int refresh_ifaces(int fd, iface_entry_t *list, int cur_cnt, bool *changed) {
    *changed = false;
    if (g_has_test_ip) {
        if (cur_cnt == 1 && list[0].addr.s_addr == g_test_ip.s_addr) return 1;
        list[0].ifindex = 1;
        snprintf(list[0].name, sizeof(list[0].name), "lo");
        list[0].addr = g_test_ip;
        list[0].netmask.s_addr = 0;
        list[0].joined = false;
        *changed = true;
        return 1;
    }

    struct ifaddrs *ifa = NULL;
    if (getifaddrs(&ifa) != 0) return cur_cnt;

    iface_entry_t next[MAX_IFACES];
    int ncnt = 0;
    for (struct ifaddrs *p = ifa; p && ncnt < MAX_IFACES; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
        if (!(p->ifa_flags & IFF_UP) || (p->ifa_flags & IFF_LOOPBACK)) continue;
        if (!(p->ifa_flags & IFF_MULTICAST)) continue;
        struct sockaddr_in *sin = (struct sockaddr_in *)p->ifa_addr;
        if (sin->sin_addr.s_addr == 0) continue;
        int idx = (int)if_nametoindex(p->ifa_name);
        if (idx <= 0) continue;
        /* Avoid duplicate ifindex */
        bool dup = false;
        for (int k = 0; k < ncnt; k++) if (next[k].ifindex == idx) { dup = true; break; }
        if (dup) continue;
        next[ncnt].ifindex = idx;
        snprintf(next[ncnt].name, sizeof(next[ncnt].name), "%s", p->ifa_name);
        next[ncnt].addr = sin->sin_addr;
        if (p->ifa_netmask && p->ifa_netmask->sa_family == AF_INET) {
            next[ncnt].netmask = ((struct sockaddr_in *)p->ifa_netmask)->sin_addr;
        } else {
            next[ncnt].netmask.s_addr = htonl(0xFFFFFF00U);
        }
        next[ncnt].joined = false;
        ncnt++;
    }
    freeifaddrs(ifa);

    /* Drop removed interfaces */
    for (int i = 0; i < cur_cnt; i++) {
        bool keep = false;
        for (int j = 0; j < ncnt; j++) {
            if (next[j].ifindex == list[i].ifindex && next[j].addr.s_addr == list[i].addr.s_addr) {
                keep = true;
                next[j].joined = list[i].joined;
                break;
            }
        }
        if (!keep) {
            if (list[i].joined && !g_unicast_only) {
                struct ip_mreqn mreq;
                memset(&mreq, 0, sizeof(mreq));
                inet_aton(MDNS_ADDR, &mreq.imr_multiaddr);
                mreq.imr_ifindex = list[i].ifindex;
                (void)setsockopt(fd, IPPROTO_IP, IP_DROP_MEMBERSHIP, &mreq, sizeof(mreq));
            }
            *changed = true;
        }
    }

    /* Join new interfaces */
    for (int j = 0; j < ncnt; j++) {
        if (!next[j].joined) {
            if (!g_unicast_only) {
                struct ip_mreqn mreq;
                memset(&mreq, 0, sizeof(mreq));
                inet_aton(MDNS_ADDR, &mreq.imr_multiaddr);
                mreq.imr_address = next[j].addr;
                mreq.imr_ifindex = next[j].ifindex;
                if (setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) == 0 || errno == EADDRINUSE) {
                    next[j].joined = true;
                }
            }
            *changed = true;
        }
    }

    memcpy(list, next, sizeof(iface_entry_t) * (size_t)ncnt);
    return ncnt;
}

static bool is_ipv4_link_local(struct in_addr a) {
    return (ntohl(a.s_addr) & 0xFFFF0000U) == 0xA9FE0000U;
}

static const iface_entry_t *find_iface_for_query(const iface_entry_t *list, int cnt,
                                                 int ifindex, struct in_addr src_ip) {
    if (cnt <= 0) return NULL;
    if (g_has_test_ip) return &list[0];
    for (int i = 0; i < cnt; i++) {
        if (ifindex > 0 && list[i].ifindex != ifindex) continue;
        /* RFC 6762 §11: ignore off-subnet queries to prevent remote unicast reflection & fingerprinting */
        uint32_t mask = list[i].netmask.s_addr ? list[i].netmask.s_addr : htonl(0xFFFFFF00U);
        if ((src_ip.s_addr & mask) == (list[i].addr.s_addr & mask) ||
            (is_ipv4_link_local(src_ip) && is_ipv4_link_local(list[i].addr))) {
            return &list[i];
        }
    }
    return NULL;
}

static void send_pkt(int fd, const dns_pkt_t *p, const struct sockaddr_in *dst, int out_ifindex, struct in_addr src_ip) {
    if (p->ancount == 0) return;
    if (!g_unicast_only && out_ifindex > 0 && dst->sin_addr.s_addr == inet_addr(MDNS_ADDR)) {
        struct ip_mreqn mreq;
        memset(&mreq, 0, sizeof(mreq));
        mreq.imr_address = src_ip;
        mreq.imr_ifindex = out_ifindex;
        (void)setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &mreq, sizeof(mreq));
    }
    (void)sendto(fd, p->buf, p->len, 0, (const struct sockaddr *)dst, sizeof(*dst));
}

static void announce_iface(int fd, const iface_entry_t *ifc, uint16_t port, uint32_t ttl) {
    if (g_unicast_only) return;
    struct sockaddr_in mcast;
    memset(&mcast, 0, sizeof(mcast));
    mcast.sin_family = AF_INET;
    mcast.sin_port = htons(port);
    inet_aton(MDNS_ADDR, &mcast.sin_addr);

    dns_pkt_t p;
    pkt_init_reply(&p, 0);
    pkt_add_a(&p, g_fqdn, ifc->addr, ttl, false);
    char arpa[64];
    format_arpa(ifc->addr, arpa, sizeof(arpa));
    pkt_add_ptr(&p, arpa, g_fqdn, DNS_CACHE_FLUSH, ttl, false);

    bool smb_up = is_smb_running();
    for (size_t i = 0; i < NUM_SERVICES; i++) {
        if (g_services[i].check_smb && !smb_up) continue;
        char inst[160];
        snprintf(inst, sizeof(inst), "%s.%s", g_instance, g_services[i].svc_type);
        pkt_add_ptr(&p, g_services[i].svc_type, inst, DNS_CLASS_IN, ttl, false);
        pkt_add_srv(&p, inst, g_services[i].port, g_fqdn, ttl, false);
        pkt_add_txt(&p, inst, g_services[i].txt, ttl, false);
    }
    pkt_finalize(&p);
    send_pkt(fd, &p, &mcast, ifc->ifindex, ifc->addr);
}

static void handle_query(int fd, const uint8_t *buf, size_t len,
                         const struct sockaddr_in *src, int in_ifindex,
                         const iface_entry_t *ifaces, int n_ifaces, uint16_t mdns_port) {
    if (len < 12) return;
    uint16_t txid = get_u16(buf + 0);
    uint16_t flags = get_u16(buf + 2);
    if (flags & 0x8000) return; /* ignore responses (QR=1) */
    if ((flags & 0x7800) != 0) return; /* only standard queries */
    uint16_t qdcount = get_u16(buf + 4);
    if (qdcount == 0 || qdcount > 32) return;

    const iface_entry_t *ifc = find_iface_for_query(ifaces, n_ifaces, in_ifindex, src->sin_addr);
    if (!ifc) return;
    struct in_addr my_ip = ifc->addr;

    char my_arpa[64];
    format_arpa(my_ip, my_arpa, sizeof(my_arpa));
    bool smb_up = is_smb_running();

    bool legacy_unicast = (ntohs(src->sin_port) != mdns_port);
    bool want_unicast = legacy_unicast || g_unicast_only;

    dns_pkt_t reply;
    pkt_init_reply(&reply, legacy_unicast ? txid : 0);
    bool added_a_additional = false;

    size_t off = 12;
    for (uint16_t q = 0; q < qdcount && off < len; q++) {
        char qname[256];
        int next = decode_name(buf, len, off, qname, sizeof(qname));
        if (next < 0 || (size_t)next + 4 > len) break;
        uint16_t qtype = get_u16(buf + next);
        uint16_t qclass_raw = get_u16(buf + next + 2);
        off = (size_t)next + 4;

        if (qclass_raw & 0x8000) want_unicast = true; /* QU bit */
        uint16_t qclass = qclass_raw & 0x7FFF;
        if (qclass != DNS_CLASS_IN && qclass != DNS_TYPE_ANY) continue;

        /* 1. Hostname A query: korraos.local */
        if (strcasecmp(qname, g_fqdn) == 0 && (qtype == DNS_TYPE_A || qtype == DNS_TYPE_ANY)) {
            pkt_add_a(&reply, g_fqdn, my_ip, MDNS_TTL, false);
            added_a_additional = true;
            continue;
        }

        /* 2. Reverse PTR query */
        if (strcasecmp(qname, my_arpa) == 0 && (qtype == DNS_TYPE_PTR || qtype == DNS_TYPE_ANY)) {
            pkt_add_ptr(&reply, my_arpa, g_fqdn, DNS_CACHE_FLUSH, MDNS_TTL, false);
            continue;
        }

        /* 3. DNS-SD meta-query: _services._dns-sd._udp.local */
        if (strcasecmp(qname, "_services._dns-sd._udp.local") == 0 &&
            (qtype == DNS_TYPE_PTR || qtype == DNS_TYPE_ANY)) {
            for (size_t i = 0; i < NUM_SERVICES; i++) {
                if (g_services[i].check_smb && !smb_up) continue;
                pkt_add_ptr(&reply, "_services._dns-sd._udp.local", g_services[i].svc_type,
                            DNS_CLASS_IN, MDNS_TTL, false);
            }
            continue;
        }

        /* 4. Per-service PTR / SRV / TXT queries */
        for (size_t i = 0; i < NUM_SERVICES; i++) {
            if (g_services[i].check_smb && !smb_up) continue;
            char inst[160];
            snprintf(inst, sizeof(inst), "%s.%s", g_instance, g_services[i].svc_type);

            if (strcasecmp(qname, g_services[i].svc_type) == 0 &&
                (qtype == DNS_TYPE_PTR || qtype == DNS_TYPE_ANY)) {
                pkt_add_ptr(&reply, g_services[i].svc_type, inst, DNS_CLASS_IN, MDNS_TTL, false);
                pkt_add_srv(&reply, inst, g_services[i].port, g_fqdn, MDNS_TTL, true);
                pkt_add_txt(&reply, inst, g_services[i].txt, MDNS_TTL, true);
                if (!added_a_additional) {
                    pkt_add_a(&reply, g_fqdn, my_ip, MDNS_TTL, true);
                    added_a_additional = true;
                }
            } else if (strcasecmp(qname, inst) == 0) {
                if (qtype == DNS_TYPE_SRV || qtype == DNS_TYPE_ANY) {
                    pkt_add_srv(&reply, inst, g_services[i].port, g_fqdn, MDNS_TTL, false);
                    if (!added_a_additional) {
                        pkt_add_a(&reply, g_fqdn, my_ip, MDNS_TTL, true);
                        added_a_additional = true;
                    }
                }
                if (qtype == DNS_TYPE_TXT || qtype == DNS_TYPE_ANY) {
                    pkt_add_txt(&reply, inst, g_services[i].txt, MDNS_TTL, false);
                }
            }
        }
    }

    if (reply.ancount == 0) return;
    pkt_finalize(&reply);

    struct sockaddr_in dst;
    if (want_unicast) {
        dst = *src;
    } else {
        memset(&dst, 0, sizeof(dst));
        dst.sin_family = AF_INET;
        dst.sin_port = htons(mdns_port);
        inet_aton(MDNS_ADDR, &dst.sin_addr);
    }
    send_pkt(fd, &reply, &dst, in_ifindex, my_ip);
}

int main(int argc, char **argv) {
    const char *host_override = NULL;
    uint16_t port = MDNS_PORT;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: %s [--hostname NAME] [--port PORT] [--unicast-only] [--test-ip IP]\n", argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--hostname") == 0 && i + 1 < argc) {
            host_override = argv[++i];
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = (uint16_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--unicast-only") == 0) {
            g_unicast_only = true;
        } else if (strcmp(argv[i], "--test-ip") == 0 && i + 1 < argc) {
            if (inet_aton(argv[++i], &g_test_ip) != 0) g_has_test_ip = true;
        }
    }

    load_hostname(host_override);

    signal(SIGINT, handle_sig);
    signal(SIGTERM, handle_sig);
    signal(SIGPIPE, SIG_IGN);

    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }
    int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
    (void)setsockopt(fd, IPPROTO_IP, IP_PKTINFO, &one, sizeof(one));
    unsigned char ttl = 255;
    (void)setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
    unsigned char loop = 0;
    (void)setsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop));

    struct sockaddr_in bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(port);
    bind_addr.sin_addr.s_addr = g_unicast_only ? htonl(INADDR_LOOPBACK) : htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        perror("bind");
        close(fd);
        return 1;
    }

    iface_entry_t ifaces[MAX_IFACES];
    int n_ifaces = 0;
    bool changed = false;
    n_ifaces = refresh_ifaces(fd, ifaces, n_ifaces, &changed);
    for (int i = 0; i < n_ifaces; i++) announce_iface(fd, &ifaces[i], port, MDNS_TTL);

    fprintf(stderr, "[korra-mdnsd] Advertising %s on %d interface(s) (port %u)\n", g_fqdn, n_ifaces, port);

    int nl_fd = -1;
    if (!g_has_test_ip) {
        nl_fd = socket(AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_ROUTE);
        if (nl_fd >= 0) {
            struct sockaddr_nl nla;
            memset(&nla, 0, sizeof(nla));
            nla.nl_family = AF_NETLINK;
            nla.nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR;
            if (bind(nl_fd, (struct sockaddr *)&nla, sizeof(nla)) < 0) {
                close(nl_fd);
                nl_fd = -1;
            }
        }
    }

    struct timespec ts0;
    clock_gettime(CLOCK_MONOTONIC, &ts0);
    int64_t boot_ms = (int64_t)ts0.tv_sec * 1000 + ts0.tv_nsec / 1000000;
    int64_t last_if_ms = boot_ms;
    bool did_followup_announce = false;

    while (g_running) {
        struct timespec tsn;
        clock_gettime(CLOCK_MONOTONIC, &tsn);
        int64_t now_ms = (int64_t)tsn.tv_sec * 1000 + tsn.tv_nsec / 1000000;
        int wait_ms;
        if (!did_followup_announce) {
            /* RFC 6762 §8.3: second startup announcement after ~2s, then purely event/query-driven */
            int64_t rem = (boot_ms + 2000) - now_ms;
            wait_ms = rem > 0 ? (int)rem : 10;
        } else if (nl_fd >= 0) {
            wait_ms = -1; /* 0 unsolicited multicast wakeups when Netlink tracks link/IP events */
        } else {
            wait_ms = 10000;
        }
        struct pollfd pfds[2];
        int nfds = 0;
        pfds[nfds].fd = fd; pfds[nfds].events = POLLIN; nfds++;
        int nl_idx = -1;
        if (nl_fd >= 0) {
            nl_idx = nfds;
            pfds[nfds].fd = nl_fd; pfds[nfds].events = POLLIN; nfds++;
        }
        int rc = poll(pfds, (nfds_t)nfds, wait_ms);
        clock_gettime(CLOCK_MONOTONIC, &tsn);
        now_ms = (int64_t)tsn.tv_sec * 1000 + tsn.tv_nsec / 1000000;

        if (rc > 0 && (pfds[0].revents & POLLIN)) {
            for (int pkt_i = 0; pkt_i < 32; pkt_i++) {
                uint8_t buf[MAX_PKT];
                struct sockaddr_in src;
                char cbuf[128];
                struct iovec iov = { .iov_base = buf, .iov_len = sizeof(buf) };
                struct msghdr msg;
                memset(&msg, 0, sizeof(msg));
                msg.msg_name = &src;
                msg.msg_namelen = sizeof(src);
                msg.msg_iov = &iov;
                msg.msg_iovlen = 1;
                msg.msg_control = cbuf;
                msg.msg_controllen = sizeof(cbuf);

                ssize_t n = recvmsg(fd, &msg, 0);
                if (n < 0) {
                    if (errno == EINTR) continue;
                    break;
                }
                if (n >= 12) {
                    int in_ifindex = 0;
                    for (struct cmsghdr *cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
                        if (cm->cmsg_level == IPPROTO_IP && cm->cmsg_type == IP_PKTINFO) {
                            struct in_pktinfo *pi = (struct in_pktinfo *)CMSG_DATA(cm);
                            in_ifindex = pi->ipi_ifindex;
                            break;
                        }
                    }
                    handle_query(fd, buf, (size_t)n, &src, in_ifindex, ifaces, n_ifaces, port);
                }
            }
        }

        bool nl_changed = false;
        if (rc > 0 && nl_idx >= 0 && (pfds[nl_idx].revents & POLLIN)) {
            char nlbuf[4096];
            while (recv(nl_fd, nlbuf, sizeof(nlbuf), MSG_DONTWAIT) > 0) { nl_changed = true; }
        }

        if (nl_changed || (nl_fd < 0 && now_ms - last_if_ms >= 10000)) {
            last_if_ms = now_ms;
            n_ifaces = refresh_ifaces(fd, ifaces, n_ifaces, &changed);
            if (changed) {
                for (int i = 0; i < n_ifaces; i++) announce_iface(fd, &ifaces[i], port, MDNS_TTL);
            }
        }
        if (!did_followup_announce && now_ms >= boot_ms + 2000) {
            did_followup_announce = true;
            for (int i = 0; i < n_ifaces; i++) announce_iface(fd, &ifaces[i], port, MDNS_TTL);
        }
    }

    /* Send goodbye (TTL=0) so clients drop stale cache entries immediately */
    for (int i = 0; i < n_ifaces; i++) announce_iface(fd, &ifaces[i], port, 0);
    if (nl_fd >= 0) close(nl_fd);
    close(fd);
    return 0;
}
