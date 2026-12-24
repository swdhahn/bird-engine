#ifndef BIRD_NETWORK_SOCKET_NETENDPOINT_H
#define BIRD_NETWORK_SOCKET_NETENDPOINT_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>

namespace bird {

/**
 * Binary network address, trivially copyable.
 *
 * IPv4 addresses are stored in the IPv4-mapped IPv6 form (::ffff:a.b.c.d), so
 * one peer always compares equal regardless of the socket family in use.
 * IPv6 zone identifiers are not retained.
 */
struct NetEndpoint {
	std::array<uint8_t, 16> address{};
	uint16_t port = 0;

	/** True when the address holds an IPv4-mapped value. */
	bool isIPv4() const {
		static constexpr uint8_t kPrefix[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
		return std::memcmp(address.data(), kPrefix, sizeof(kPrefix)) == 0;
	}

	/** Formats "a.b.c.d:port" or "[v6]:port". Intended for logs, not hot paths. */
	std::string toString() const;

	/**
	 * Parses a numeric IPv4 or IPv6 literal without touching DNS.
	 * @throws NetAddressError when `host` is not numeric.
	 */
	static NetEndpoint parse(const std::string& host, uint16_t port);

	/**
	 * Resolves a hostname or literal. Blocks on DNS; never call on the main thread
	 * with a hostname.
	 * @throws NetAddressError when resolution fails.
	 */
	static NetEndpoint resolve(const std::string& host, uint16_t port);

	bool operator==(const NetEndpoint& other) const {
		return port == other.port && address == other.address;
	}
	bool operator!=(const NetEndpoint& other) const {
		return !(*this == other);
	}
};

}  // namespace bird

template <>
struct std::hash<bird::NetEndpoint> {
	size_t operator()(const bird::NetEndpoint& endpoint) const noexcept {
		uint64_t high = 0;
		uint64_t low = 0;
		std::memcpy(&high, endpoint.address.data(), 8);
		std::memcpy(&low, endpoint.address.data() + 8, 8);
		uint64_t mixed = high * 0x9e3779b97f4a7c15ull ^ low;
		mixed = (mixed ^ endpoint.port) * 0xbf58476d1ce4e5b9ull;
		mixed ^= mixed >> 32;
		return static_cast<size_t>(mixed);
	}
};

#endif	// BIRD_NETWORK_SOCKET_NETENDPOINT_H
