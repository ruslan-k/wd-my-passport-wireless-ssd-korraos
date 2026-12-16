/* Mixed A+AAAA lookup can fail outright or return only unreachable IPv6. */
#define _GNU_SOURCE
#include <assert.h>
#include <netdb.h>
static int mode, calls;
static int lookup(const char *host, const char *port, const struct addrinfo *h, struct addrinfo **r) {
    (void)host;
    ++calls;
    if (h->ai_family == AF_UNSPEC && !mode) return EAI_AGAIN;
    struct addrinfo numeric = {.ai_flags=AI_NUMERICHOST, .ai_socktype=SOCK_STREAM};
    return getaddrinfo(h->ai_family == AF_INET ? "127.0.0.1" : "::1", port, &numeric, r);
}
#define getaddrinfo lookup
#include "../src/korra-debridd/debrid_http.c"

int main(void) {
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sa = {.sin_family=AF_INET, .sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof(sa);
    assert(!bind(listener,(struct sockaddr *)&sa,len) && !listen(listener,4));
    assert(!getsockname(listener,(struct sockaddr *)&sa,&len));
    parsed_url_t u = {.host="fixture.invalid", .port=ntohs(sa.sin_port)};
    for (mode=0;mode<2;mode++) {
        conn_t conn; char err[80]; calls=0;
        assert(conn_open(&u,1,&conn,err,sizeof(err)) && calls==2);
        conn_close(&conn);
    }
    close(listener);
    puts("Debrid DNS and IPv6-only recovery PASS");
}
