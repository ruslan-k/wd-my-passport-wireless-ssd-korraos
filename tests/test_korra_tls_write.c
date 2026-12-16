/* Run from repo root: cc -O1 -ffunction-sections -Wl,--gc-sections tests/test_korra_tls_write.c -o ./check-write && ./check-write */
#define KORRA_TLS
#define main webd_main
#include "../src/korra-webd/korra-webd.c"
#undef main
#include <assert.h>

static int calls;
ssize_t gnutls_record_send(gnutls_session_t s, const void *data, size_t len) {
    (void)s; (void)data; (void)len;
    ++calls;
    return GNUTLS_E_AGAIN; /* blocking socket hit SO_SNDTIMEO */
}

int main(void) {
    int fd[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
    g_client_conn = (client_conn_t){ .fd = fd[0], .is_tls = true, .keep_alive = true };
    assert(net_write_all(fd[0], "x", 1) == -1);
    printf("TLS calls after send timeout: %d\n", calls);
    assert(calls == 1 && !g_client_conn.keep_alive);
    close(fd[0]);
    close(fd[1]);
}
