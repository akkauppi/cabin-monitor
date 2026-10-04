#include "setup_socket.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdint.h>
#include <string.h>

static bool ipv4(const struct sockaddr_storage *address, socklen_t length, uint32_t *out) {
    if (!address || length < sizeof(struct sockaddr)) return false;
    uint32_t network;
    if (address->ss_family == AF_INET && length >= sizeof(struct sockaddr_in)) {
        struct sockaddr_in v4;
        memcpy(&v4, address, sizeof v4);
        network = v4.sin_addr.s_addr;
    } else if (address->ss_family == AF_INET6 && length >= sizeof(struct sockaddr_in6)) {
        struct sockaddr_in6 v6;
        memcpy(&v6, address, sizeof v6);
        if (!IN6_IS_ADDR_V4MAPPED(&v6.sin6_addr)) return false;
        memcpy(&network, &v6.sin6_addr.s6_addr[12], sizeof network);
    } else return false;
    *out = ntohl(network);
    return true;
}

bool cabin_setup_addresses_allowed(const struct sockaddr_storage *local, socklen_t local_length,
                                   const struct sockaddr_storage *peer, socklen_t peer_length) {
    uint32_t local_ip, peer_ip;
    return ipv4(local, local_length, &local_ip) && ipv4(peer, peer_length, &peer_ip) &&
        local_ip == UINT32_C(0xc0a80401) &&
        (peer_ip & UINT32_C(0xffffff00)) == UINT32_C(0xc0a80400);
}

bool cabin_setup_socket_allowed(int fd) {
    struct sockaddr_storage local = {0}, peer = {0};
    socklen_t local_length = sizeof local, peer_length = sizeof peer;
    if (getsockname(fd, (struct sockaddr *)&local, &local_length) ||
        getpeername(fd, (struct sockaddr *)&peer, &peer_length)) return false;
    return cabin_setup_addresses_allowed(&local, local_length, &peer, peer_length);
}
