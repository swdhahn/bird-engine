#ifndef BIRD_NETWORK_DISCOVERY_LOCALNETWORKS_H
#define BIRD_NETWORK_DISCOVERY_LOCALNETWORKS_H

#include <cstdint>
#include <vector>

#include "../socket/NetEndpoint.h"

namespace bird {

/**
 * Addresses that together reach every server nearby: the IPv4 broadcast
 * address of each network this computer belongs to, and the computer itself.
 * Networks that offer IPv6 alone are not covered.
 * @param port Port of every returned endpoint.
 */
std::vector<NetEndpoint> localNetworks(uint16_t port);

}  // namespace bird

#endif	// BIRD_NETWORK_DISCOVERY_LOCALNETWORKS_H
