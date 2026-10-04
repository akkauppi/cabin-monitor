#pragma once
#include <stdbool.h>
#include <sys/socket.h>

/* Accept only IPv4 setup-AP endpoints, including their IPv4-mapped IPv6
 * representation returned by the SDK's dual-stack HTTP listening socket. */
bool cabin_setup_addresses_allowed(const struct sockaddr_storage *local, socklen_t local_length,
                                   const struct sockaddr_storage *peer, socklen_t peer_length);
bool cabin_setup_socket_allowed(int fd);
