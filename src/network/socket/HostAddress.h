#ifndef BIRD_NETWORK_SOCKET_HOSTADDRESS_H
#define BIRD_NETWORK_SOCKET_HOSTADDRESS_H

#include <cstdint>
#include <string>

namespace bird {

/** A host as people write it, before any lookup. */
struct HostAddress {
	/** Name or numeric address, without brackets. */
	std::string host;
	uint16_t port = 0;

	/**
	 * Accepts `host`, `host:port`, `[v6]`, `[v6]:port`, and a bare IPv6 address.
	 * @param defaultPort Applies when the text names none.
	 * @throws std::invalid_argument for anything else.
	 */
	static HostAddress parse(const std::string& text, uint16_t defaultPort);
};

}  // namespace bird

#endif	// BIRD_NETWORK_SOCKET_HOSTADDRESS_H
