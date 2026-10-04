#include "setup_socket.h"
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>

static socklen_t address(struct sockaddr_storage *out, int family, const char *text) {
    memset(out, 0, sizeof *out);
    if (family == AF_INET) {
        struct sockaddr_in v4 = {.sin_family = AF_INET};
        assert(inet_pton(AF_INET, text, &v4.sin_addr) == 1);
        memcpy(out, &v4, sizeof v4);
        return sizeof v4;
    }
    struct sockaddr_in6 v6 = {.sin6_family = AF_INET6};
    assert(inet_pton(AF_INET6, text, &v6.sin6_addr) == 1);
    memcpy(out, &v6, sizeof v6);
    return sizeof v6;
}

int main(void) {
    struct sockaddr_storage local, peer;
    for (unsigned mapped = 0; mapped < 2; ++mapped) {
        int family = mapped ? AF_INET6 : AF_INET;
        socklen_t a = address(&local, family, mapped ? "::ffff:192.168.4.1" : "192.168.4.1");
        socklen_t b = address(&peer, family, mapped ? "::ffff:192.168.4.2" : "192.168.4.2");
        assert(cabin_setup_addresses_allowed(&local, a, &peer, b));
        assert(!cabin_setup_addresses_allowed(&local, a - 1, &peer, b));
        assert(!cabin_setup_addresses_allowed(&local, a, &peer, b - 1));
        b = address(&peer, family, mapped ? "::ffff:192.168.1.2" : "192.168.1.2");
        assert(!cabin_setup_addresses_allowed(&local, a, &peer, b));
        b = address(&peer, family, mapped ? "::ffff:192.168.4.2" : "192.168.4.2");
        a = address(&local, family, mapped ? "::ffff:192.168.1.1" : "192.168.1.1");
        assert(!cabin_setup_addresses_allowed(&local, a, &peer, b));
    }
    socklen_t a = address(&local, AF_INET6, "::ffff:192.168.4.1");
    const char *rejected[] = {"::1", "fe80::1234", "2001:db8::1", "::192.168.4.2"};
    for (unsigned i = 0; i < sizeof rejected / sizeof rejected[0]; ++i) {
        socklen_t b = address(&peer, AF_INET6, rejected[i]);
        assert(!cabin_setup_addresses_allowed(&local, a, &peer, b));
    }
    assert(!cabin_setup_socket_allowed(-1));
    puts("PASS setup socket: IPv4 and mapped IPv4 accepted; other networks, native IPv6 and truncated addresses rejected");
    return 0;
}
