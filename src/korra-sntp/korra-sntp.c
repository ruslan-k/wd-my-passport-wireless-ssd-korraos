/*
 * korra-sntp — Lightweight native C SNTPv4 (RFC 4330) client & RFC 8536 TZif2 writer
 *
 * Usage:
 *   korra-sntp sync <server> [--port PORT] [--dry-run]
 *   korra-sntp write-tzif <posix_tz> <output_path>
 *
 * Copyright (c) 2026 Ruslan K. (MIT License)
 */

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#define NTP_UNIX_OFFSET  2208988800ULL
#define MIN_VALID_EPOCH  1704067200ULL /* 2024-01-01 */
#define MAX_VALID_EPOCH  4102444800ULL /* 2100-01-01 */

static uint32_t get_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xFF);
    p[2] = (uint8_t)((v >> 8) & 0xFF);
    p[3] = (uint8_t)(v & 0xFF);
}

static bool valid_posix_tz(const char *s) {
    size_t n = strlen(s);
    if (n < 1 || n > 64) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(isalnum(c) || c == '+' || c == '-' || c == ',' || c == '.' ||
              c == ':' || c == '/' || c == '<' || c == '>')) {
            return false;
        }
    }
    return true;
}

/* Parse standard offset (seconds east of UTC) and short abbrev from POSIX TZ string */
static void parse_posix_std(const char *tz, int32_t *off_sec, char *abbr, size_t asz) {
    *off_sec = 0;
    const char *p = tz;
    size_t j = 0;
    if (*p == '<') {
        p++;
        while (*p && *p != '>' && j + 1 < asz) abbr[j++] = *p++;
        if (*p == '>') p++;
    } else {
        while (*p && isalpha((unsigned char)*p) && j + 1 < asz) abbr[j++] = *p++;
    }
    if (j == 0) snprintf(abbr, asz, "UTC");
    else abbr[j] = '\0';

    /* POSIX sign is inverted: "+4" means 4h WEST (-14400s), "-4" means 4h EAST (+14400s) */
    int sign = 1;
    if (*p == '+') { sign = 1; p++; }
    else if (*p == '-') { sign = -1; p++; }
    int hh = 0, mm = 0, ss = 0;
    if (isdigit((unsigned char)*p)) {
        hh = (int)strtol(p, (char **)&p, 10);
        if (*p == ':') { p++; mm = (int)strtol(p, (char **)&p, 10); }
        if (*p == ':') { p++; ss = (int)strtol(p, (char **)&p, 10); }
        *off_sec = -sign * (hh * 3600 + mm * 60 + ss);
    }
}

static size_t append_tzif_block(uint8_t *out, int32_t off_sec, const char *abbr, bool is64) {
    size_t alen = strlen(abbr);
    size_t pos = 0;
    memset(out, 0, 44);
    memcpy(out, "TZif2", 5);
    /* tzh_timecnt = 1 (single epoch-0 transition so glibc evaluates v2 POSIX footer), typecnt = 1, charcnt = alen + 1 */
    put_be32(out + 32, 1);
    put_be32(out + 36, 1);
    put_be32(out + 40, (uint32_t)(alen + 1));
    pos = 44;
    if (is64) { memset(out + pos, 0, 8); pos += 8; }
    else      { memset(out + pos, 0, 4); pos += 4; }
    out[pos++] = 0; /* type index 0 */
    put_be32(out + pos, (uint32_t)off_sec);
    pos += 4;
    out[pos++] = 0; /* isdst */
    out[pos++] = 0; /* abbrind */
    memcpy(out + pos, abbr, alen + 1);
    pos += alen + 1;
    return pos;
}

static int cmd_write_tzif(const char *posix_tz, const char *out_path) {
    if (!valid_posix_tz(posix_tz)) {
        fprintf(stderr, "invalid_posix_tz\n");
        return 1;
    }
    int32_t off_sec = 0;
    char abbr[16];
    parse_posix_std(posix_tz, &off_sec, abbr, sizeof(abbr));

    uint8_t buf[512];
    size_t len = 0;
    len += append_tzif_block(buf + len, off_sec, abbr, false);
    len += append_tzif_block(buf + len, off_sec, abbr, true);
    buf[len++] = '\n';
    size_t tlen = strlen(posix_tz);
    memcpy(buf + len, posix_tz, tlen);
    len += tlen;
    buf[len++] = '\n';

    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", out_path, (long)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) { perror("open"); return 1; }
    ssize_t w = write(fd, buf, len);
    (void)fsync(fd);
    close(fd);
    if (w != (ssize_t)len || rename(tmp, out_path) != 0) {
        unlink(tmp);
        return 1;
    }
    chmod(out_path, 0644);
    return 0;
}

static int cmd_sync(const char *server, const char *port_str, bool dry_run, uint64_t max_step) {
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;

    if (getaddrinfo(server, port_str, &hints, &res) != 0 || !res) {
        fprintf(stderr, "{\"ok\":false,\"error\":\"dns_failed\"}\n");
        return 1;
    }

    int ret = 1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        int fd = socket(ai->ai_family, ai->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, ai->ai_protocol);
        if (fd < 0) continue;

        uint8_t req[48];
        memset(req, 0, sizeof(req));
        req[0] = 0x23; /* LI=0, VN=4, Mode=3 (client) */
        /* Populate 64-bit Transmit Timestamp with random nonce for RFC 4330 §5 anti-spoofing */
        {
            int rfd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
            ssize_t rn = (rfd >= 0) ? read(rfd, req + 40, 8) : -1;
            if (rfd >= 0) close(rfd);
            if (rn != 8) {
                struct timeval tvn;
                gettimeofday(&tvn, NULL);
                put_be32(req + 40, (uint32_t)tvn.tv_sec ^ (uint32_t)getpid());
                put_be32(req + 44, (uint32_t)tvn.tv_usec ^ 0xA55A9669U);
            }
            if (get_be32(req + 40) == 0 && get_be32(req + 44) == 0) req[47] = 1;
        }

        if (sendto(fd, req, sizeof(req), 0, ai->ai_addr, ai->ai_addrlen) != (ssize_t)sizeof(req)) {
            close(fd);
            continue;
        }

        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        if (poll(&pfd, 1, 3000) <= 0) {
            close(fd);
            continue;
        }

        uint8_t rsp[64];
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        ssize_t n = recvfrom(fd, rsp, sizeof(rsp), 0, (struct sockaddr *)&from, &from_len);
        close(fd);
        if (n < 48 || from_len < sizeof(struct sockaddr_in)) continue;

        /* Reject off-path spoofed UDP packets not matching the queried server IP & port */
        const struct sockaddr_in *want = (const struct sockaddr_in *)ai->ai_addr;
        if (from.sin_family != AF_INET ||
            from.sin_addr.s_addr != want->sin_addr.s_addr ||
            from.sin_port != want->sin_port) {
            continue;
        }

        uint8_t mode = rsp[0] & 0x07;
        uint8_t stratum = rsp[1];
        if ((mode != 4 && mode != 5) || stratum == 0 || stratum > 15) continue;

        /* Verify Originate Timestamp matches our random Transmit Timestamp nonce */
        if (memcmp(rsp + 24, req + 40, 8) != 0) continue;

        uint32_t ntp_sec = get_be32(rsp + 40);
        uint32_t ntp_frac = get_be32(rsp + 44);
        if ((uint64_t)ntp_sec < NTP_UNIX_OFFSET) continue;
        uint64_t epoch = (uint64_t)ntp_sec - NTP_UNIX_OFFSET;
        uint64_t max_valid_epoch = (sizeof(time_t) == 4) ? 2147483647ULL : MAX_VALID_EPOCH;
        if (epoch < MIN_VALID_EPOCH || epoch > max_valid_epoch) continue;
        uint32_t usec = (uint32_t)(((uint64_t)ntp_frac * 1000000ULL) >> 32);

        /* MITM clock-jump guard: when clock is already valid, bound step delta */
        if (max_step > 0) {
            struct timeval cur;
            if (gettimeofday(&cur, NULL) == 0 && (uint64_t)cur.tv_sec >= MIN_VALID_EPOCH) {
                uint64_t now_s = (uint64_t)cur.tv_sec;
                uint64_t delta = (epoch > now_s) ? (epoch - now_s) : (now_s - epoch);
                if (delta > max_step) {
                    fprintf(stderr, "{\"ok\":false,\"error\":\"ntp_step_too_large\",\"delta\":%llu,\"max_step\":%llu}\n",
                            (unsigned long long)delta, (unsigned long long)max_step);
                    ret = 1;
                    break;
                }
            }
        }

        if (!dry_run) {
            struct timeval tv;
            tv.tv_sec = (time_t)epoch;
            tv.tv_usec = (suseconds_t)usec;
            if (settimeofday(&tv, NULL) != 0) {
                fprintf(stderr, "{\"ok\":false,\"error\":\"settimeofday_failed\"}\n");
                ret = 1;
                break;
            }
        }
        printf("{\"ok\":true,\"source\":\"ntp\",\"server\":\"%s\",\"stratum\":%u,\"epoch\":%llu}\n",
               server, (unsigned)stratum, (unsigned long long)epoch);
        ret = 0;
        break;
    }
    freeaddrinfo(res);
    return ret;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "Usage:\n  %s sync <server> [--port PORT] [--max-step SEC] [--dry-run]\n  %s write-tzif <posix_tz> <path>\n",
                argv[0], argv[0]);
        return 2;
    }
    if (strcmp(argv[1], "write-tzif") == 0 && argc >= 4) {
        return cmd_write_tzif(argv[2], argv[3]);
    }
    if (strcmp(argv[1], "sync") == 0) {
        const char *server = argv[2];
        const char *port = "123";
        bool dry_run = false;
        uint64_t max_step = 0;
        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = argv[++i];
            else if (strcmp(argv[i], "--max-step") == 0 && i + 1 < argc) max_step = strtoull(argv[++i], NULL, 10);
            else if (strcmp(argv[i], "--dry-run") == 0) dry_run = true;
        }
        return cmd_sync(server, port, dry_run, max_step);
    }
    return 2;
}
