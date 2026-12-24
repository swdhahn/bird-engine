#include "UdpSocket.h"

#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>

#include "../NetErrors.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace bird {
namespace {

constexpr uintptr_t kInvalidHandle = static_cast<uintptr_t>(-1);
constexpr int kSocketBufferBytes = 1 << 20;

#if defined(_WIN32)
using NativeSocket = SOCKET;

void ensureSocketLibrary() {
	struct WinsockProcess {
		WinsockProcess() {
			WSADATA data;
			if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
				throw NetSocketError("UdpSocket: WSAStartup failed");
			}
		}
		~WinsockProcess() {
			WSACleanup();
		}
	};
	static WinsockProcess process;
	(void)process;
}

int lastError() {
	return WSAGetLastError();
}
bool nothingWaiting(int error) {
	return error == WSAEWOULDBLOCK;
}
void closeNative(NativeSocket handle) {
	closesocket(handle);
}
#else
using NativeSocket = int;

void ensureSocketLibrary() {}
int lastError() {
	return errno;
}
bool nothingWaiting(int error) {
	return error == EAGAIN || error == EWOULDBLOCK;
}
void closeNative(NativeSocket handle) {
	::close(handle);
}
#endif

/** Receive attempts per call, bounding time spent skipping per-peer socket errors. */
constexpr int kMaxReceiveAttempts = 64;

NativeSocket native(uintptr_t handle) {
	return static_cast<NativeSocket>(handle);
}

[[noreturn]] void failSocket(const char* operation, int error) {
	throw NetSocketError(
			std::string("UdpSocket: ") + operation + " failed (" + std::to_string(error) + ")");
}

bool setOption(uintptr_t handle, int level, int name, int value) {
	return setsockopt(native(handle), level, name, reinterpret_cast<const char*>(&value),
				   sizeof(value)) == 0;
}

socklen_t toNative(const NetEndpoint& endpoint, bool ipv6, sockaddr_storage& out) {
	std::memset(&out, 0, sizeof(out));
	if (ipv6) {
		auto* target = reinterpret_cast<sockaddr_in6*>(&out);
		target->sin6_family = AF_INET6;
		target->sin6_port = htons(endpoint.port);
		std::memcpy(&target->sin6_addr, endpoint.address.data(), 16);
		return sizeof(sockaddr_in6);
	}
	auto* target = reinterpret_cast<sockaddr_in*>(&out);
	target->sin_family = AF_INET;
	target->sin_port = htons(endpoint.port);
	std::memcpy(&target->sin_addr, endpoint.address.data() + 12, 4);
	return sizeof(sockaddr_in);
}

NetEndpoint mappedIPv4(const void* fourBytes, uint16_t port) {
	NetEndpoint endpoint;
	endpoint.address[10] = 0xff;
	endpoint.address[11] = 0xff;
	std::memcpy(endpoint.address.data() + 12, fourBytes, 4);
	endpoint.port = port;
	return endpoint;
}

bool fromNative(const sockaddr* source, NetEndpoint& out) {
	if (source->sa_family == AF_INET) {
		const auto* ipv4 = reinterpret_cast<const sockaddr_in*>(source);
		out = mappedIPv4(&ipv4->sin_addr, ntohs(ipv4->sin_port));
		return true;
	}
	if (source->sa_family == AF_INET6) {
		const auto* ipv6 = reinterpret_cast<const sockaddr_in6*>(source);
		std::memcpy(out.address.data(), &ipv6->sin6_addr, 16);
		out.port = ntohs(ipv6->sin6_port);
		return true;
	}
	return false;
}

bool parseNumeric(const std::string& host, uint16_t port, NetEndpoint& out) {
	in_addr ipv4{};
	if (inet_pton(AF_INET, host.c_str(), &ipv4) == 1) {
		out = mappedIPv4(&ipv4, port);
		return true;
	}
	in6_addr ipv6{};
	if (inet_pton(AF_INET6, host.c_str(), &ipv6) == 1) {
		std::memcpy(out.address.data(), &ipv6, 16);
		out.port = port;
		return true;
	}
	return false;
}

}  // namespace

void requireSendable(const uint8_t* data, size_t size) {
	if (data == nullptr || size == 0) {
		throw std::invalid_argument("NetSocket: empty datagram");
	}
	if (size > kNetMaxDatagram) {
		throw std::invalid_argument("NetSocket: datagram exceeds kNetMaxDatagram");
	}
}

std::string NetEndpoint::toString() const {
	char text[INET6_ADDRSTRLEN] = {};
	if (isIPv4()) {
		inet_ntop(AF_INET, address.data() + 12, text, sizeof(text));
		return std::string(text) + ":" + std::to_string(port);
	}
	inet_ntop(AF_INET6, address.data(), text, sizeof(text));
	return "[" + std::string(text) + "]:" + std::to_string(port);
}

NetEndpoint NetEndpoint::parse(const std::string& host, uint16_t port) {
	ensureSocketLibrary();
	NetEndpoint endpoint;
	if (!parseNumeric(host, port, endpoint)) {
		throw NetAddressError("NetEndpoint: '" + host + "' is not a numeric address");
	}
	return endpoint;
}

NetEndpoint NetEndpoint::resolve(const std::string& host, uint16_t port) {
	ensureSocketLibrary();
	NetEndpoint endpoint;
	if (parseNumeric(host, port, endpoint)) return endpoint;
	addrinfo hints{};
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_DGRAM;
	addrinfo* raw = nullptr;
	if (host.empty() || getaddrinfo(host.c_str(), nullptr, &hints, &raw) != 0) {
		throw NetAddressError("NetEndpoint: cannot resolve '" + host + "'");
	}
	const std::unique_ptr<addrinfo, void (*)(addrinfo*)> results(
			raw, [](addrinfo* list) { freeaddrinfo(list); });
	for (const addrinfo* entry = results.get(); entry != nullptr; entry = entry->ai_next) {
		if (entry->ai_addr != nullptr && fromNative(entry->ai_addr, endpoint)) {
			endpoint.port = port;
			return endpoint;
		}
	}
	throw NetAddressError("NetEndpoint: no usable address for '" + host + "'");
}

UdpSocket::UdpSocket(const std::string& bindAddress, uint16_t port) {
#if defined(__EMSCRIPTEN__)
	(void)bindAddress;
	(void)port;
	throw NetSocketError("UdpSocket: web builds do not support multiplayer yet");
#else
	ensureSocketLibrary();
	if (!bindAddress.empty()) {
		const NetEndpoint local = NetEndpoint::parse(bindAddress, port);
		open(!local.isIPv4(), local, false);
		return;
	}
	NetEndpoint any;
	any.port = port;
	try {
		open(true, any, true);
	} catch (const NetSocketError&) {
		open(false, any, false);
	}
#endif
}

UdpSocket::~UdpSocket() {
	closeHandle();
}

void UdpSocket::closeHandle() {
	if (m_handle == kInvalidHandle) return;
	closeNative(native(m_handle));
	m_handle = kInvalidHandle;
}

void UdpSocket::open(bool ipv6, const NetEndpoint& local, bool dualStack) {
	const NativeSocket handle = ::socket(ipv6 ? AF_INET6 : AF_INET, SOCK_DGRAM, 0);
#if defined(_WIN32)
	if (handle == INVALID_SOCKET) failSocket("socket", lastError());
#else
	if (handle < 0) failSocket("socket", lastError());
#endif
	m_handle = static_cast<uintptr_t>(handle);
	m_ipv6 = ipv6;
	auto failClosed = [this](const char* operation) {
		const int error = lastError();
		closeHandle();
		failSocket(operation, error);
	};

#if defined(_WIN32)
	u_long nonBlocking = 1;
	if (ioctlsocket(handle, FIONBIO, &nonBlocking) != 0) failClosed("ioctlsocket");
	// Without this, one ICMP port-unreachable makes later receives fail.
	BOOL reportReset = FALSE;
	DWORD returned = 0;
	WSAIoctl(handle, SIO_UDP_CONNRESET, &reportReset, sizeof(reportReset), nullptr, 0, &returned,
			nullptr, nullptr);
#else
	const int flags = fcntl(handle, F_GETFL, 0);
	if (flags < 0 || fcntl(handle, F_SETFL, flags | O_NONBLOCK) < 0) failClosed("fcntl");
	if (fcntl(handle, F_SETFD, FD_CLOEXEC) < 0) failClosed("fcntl");
#endif
	if (ipv6 && !setOption(m_handle, IPPROTO_IPV6, IPV6_V6ONLY, dualStack ? 0 : 1)) {
		failClosed("setsockopt IPV6_V6ONLY");
	}
	// Buffer sizes are advisory: the system may clamp them.
	setOption(m_handle, SOL_SOCKET, SO_RCVBUF, kSocketBufferBytes);
	setOption(m_handle, SOL_SOCKET, SO_SNDBUF, kSocketBufferBytes);

	sockaddr_storage storage;
	const socklen_t length = toNative(local, ipv6, storage);
	if (::bind(handle, reinterpret_cast<const sockaddr*>(&storage), length) != 0) {
		failClosed("bind");
	}
	socklen_t boundLength = sizeof(storage);
	if (getsockname(handle, reinterpret_cast<sockaddr*>(&storage), &boundLength) != 0 ||
			!fromNative(reinterpret_cast<const sockaddr*>(&storage), m_local)) {
		failClosed("getsockname");
	}
}

bool UdpSocket::send(const NetEndpoint& to, const uint8_t* data, size_t size) {
	requireSendable(data, size);
	if (!m_ipv6 && !to.isIPv4()) return false;
	sockaddr_storage storage;
	const socklen_t length = toNative(to, m_ipv6, storage);
	const auto sent = ::sendto(native(m_handle), reinterpret_cast<const char*>(data),
			static_cast<int>(size), 0, reinterpret_cast<const sockaddr*>(&storage), length);
	return sent >= 0 && static_cast<size_t>(sent) == size;
}

void UdpSocket::allowBroadcast() {
	setOption(m_handle, SOL_SOCKET, SO_BROADCAST, 1);
}

bool UdpSocket::waitReadable(int milliseconds) const {
#if defined(_WIN32)
	WSAPOLLFD state{native(m_handle), POLLRDNORM, 0};
	return WSAPoll(&state, 1, milliseconds) != 0;
#else
	pollfd state{native(m_handle), POLLIN, 0};
	return ::poll(&state, 1, milliseconds) != 0;
#endif
}

bool UdpSocket::receive(NetEndpoint& from, uint8_t* buffer, size_t capacity, size_t& size) {
	if (buffer == nullptr || capacity == 0) {
		throw std::invalid_argument("UdpSocket: empty receive buffer");
	}
	for (int attempt = 0; attempt < kMaxReceiveAttempts; attempt++) {
		sockaddr_storage storage;
		socklen_t length = sizeof(storage);
		const auto received = ::recvfrom(native(m_handle), reinterpret_cast<char*>(buffer),
				static_cast<int>(capacity), 0, reinterpret_cast<sockaddr*>(&storage), &length);
		if (received < 0) {
			if (nothingWaiting(lastError())) return false;
			continue;  // an oversized datagram or a queued ICMP error; skip
		}
		if (!fromNative(reinterpret_cast<const sockaddr*>(&storage), from)) continue;
		size = static_cast<size_t>(received);
		return true;
	}
	return false;
}

}  // namespace bird
