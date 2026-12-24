#include "LocalNetworks.h"

#include <algorithm>
#include <cstddef>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

// After the socket headers, whose types it needs.
#include <iphlpapi.h>
#elif !defined(__EMSCRIPTEN__)
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#endif

namespace bird {
namespace {

using IPv4 = std::array<uint8_t, 4>;

#if defined(_WIN32)
std::vector<IPv4> broadcastAddresses() {
	constexpr ULONG kFlags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
							 GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME;
	ULONG size = 16 * 1024;
	std::vector<std::max_align_t> buffer;
	ULONG result = ERROR_BUFFER_OVERFLOW;
	IP_ADAPTER_ADDRESSES* first = nullptr;
	for (int attempt = 0; attempt < 3 && result == ERROR_BUFFER_OVERFLOW; attempt++) {
		buffer.resize(size / sizeof(std::max_align_t) + 1);
		first = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
		result = GetAdaptersAddresses(AF_INET, kFlags, nullptr, first, &size);
	}
	std::vector<IPv4> found;
	if (result != NO_ERROR) return found;
	for (const auto* adapter = first; adapter != nullptr; adapter = adapter->Next) {
		if (adapter->OperStatus != IfOperStatusUp) continue;
		for (const auto* entry = adapter->FirstUnicastAddress; entry != nullptr;
				entry = entry->Next) {
			const auto* address = reinterpret_cast<const sockaddr_in*>(entry->Address.lpSockaddr);
			if (address->sin_family != AF_INET || entry->OnLinkPrefixLength > 30) continue;
			const uint32_t hosts = 0xffffffffu >> entry->OnLinkPrefixLength;
			const uint32_t broadcast = ntohl(address->sin_addr.s_addr) | hosts;
			found.push_back(
					{static_cast<uint8_t>(broadcast >> 24), static_cast<uint8_t>(broadcast >> 16),
							static_cast<uint8_t>(broadcast >> 8), static_cast<uint8_t>(broadcast)});
		}
	}
	return found;
}
#elif !defined(__EMSCRIPTEN__)
std::vector<IPv4> broadcastAddresses() {
	std::vector<IPv4> found;
	ifaddrs* first = nullptr;
	if (getifaddrs(&first) != 0) return found;
	for (const ifaddrs* entry = first; entry != nullptr; entry = entry->ifa_next) {
		if (entry->ifa_addr == nullptr || entry->ifa_addr->sa_family != AF_INET ||
				(entry->ifa_flags & IFF_UP) == 0 || (entry->ifa_flags & IFF_BROADCAST) == 0 ||
				entry->ifa_broadaddr == nullptr) {
			continue;
		}
		const auto* address = reinterpret_cast<const sockaddr_in*>(entry->ifa_broadaddr);
		const auto* bytes = reinterpret_cast<const uint8_t*>(&address->sin_addr);
		found.push_back({bytes[0], bytes[1], bytes[2], bytes[3]});
	}
	freeifaddrs(first);
	return found;
}
#else
std::vector<IPv4> broadcastAddresses() {
	return {};
}
#endif

}  // namespace

std::vector<NetEndpoint> localNetworks(uint16_t port) {
	std::vector<IPv4> addresses = broadcastAddresses();
	addresses.push_back({127, 0, 0, 1});
	std::sort(addresses.begin(), addresses.end());
	addresses.erase(std::unique(addresses.begin(), addresses.end()), addresses.end());
	std::vector<NetEndpoint> endpoints;
	for (const IPv4& address : addresses) {
		NetEndpoint endpoint;
		endpoint.address[10] = 0xff;
		endpoint.address[11] = 0xff;
		std::copy(address.begin(), address.end(), endpoint.address.begin() + 12);
		endpoint.port = port;
		endpoints.push_back(endpoint);
	}
	return endpoints;
}

}  // namespace bird
