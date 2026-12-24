#include "SocketTransport.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace bird {
namespace {

constexpr uintptr_t kInvalidFd = static_cast<uintptr_t>(-1);
constexpr size_t kMaxPeers = 128;
constexpr size_t kMaxOutgoing = 1u << 20;
constexpr size_t kMaxDatagram = 65507;

#if defined(_WIN32)
using NativeSocket = SOCKET;

struct WsaProcess {
	WsaProcess() {
		WSADATA data;
		if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
			throw std::runtime_error("SocketTransport: WSAStartup failed");
		}
	}
	~WsaProcess() { WSACleanup(); }
};

int lastError() { return WSAGetLastError(); }
bool isAgain(int error) { return error == WSAEWOULDBLOCK || error == WSAEINTR; }
bool isInProgress(int error) { return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS; }
void closeNative(NativeSocket fd) { closesocket(fd); }
int pollNative(WSAPOLLFD* fds, int count) { return WSAPoll(fds, static_cast<ULONG>(count), 0); }
using PollFd = WSAPOLLFD;
#else
using NativeSocket = int;

struct WsaProcess {};

int lastError() { return errno; }
bool isAgain(int error) { return error == EAGAIN || error == EWOULDBLOCK || error == EINTR; }
bool isInProgress(int error) { return error == EINPROGRESS || error == EINTR; }
void closeNative(NativeSocket fd) { ::close(fd); }
int pollNative(pollfd* fds, int count) {
	return ::poll(fds, static_cast<nfds_t>(count), 0);
}
using PollFd = pollfd;
#endif

int sendFlags() {
#if defined(MSG_NOSIGNAL)
	return MSG_NOSIGNAL;
#else
	return 0;
#endif
}

[[noreturn]] void failErrno(const char* what) {
	throw std::runtime_error(std::string(what) + " (" + std::to_string(lastError()) + ")");
}

uintptr_t adopt(NativeSocket fd) {
#if defined(_WIN32)
	if (fd == INVALID_SOCKET) return kInvalidFd;
#else
	if (fd < 0) return kInvalidFd;
#endif
	return static_cast<uintptr_t>(fd);
}

NativeSocket native(uintptr_t fd) { return static_cast<NativeSocket>(fd); }

void closeHandle(uintptr_t& fd) {
	if (fd == kInvalidFd) return;
	closeNative(native(fd));
	fd = kInvalidFd;
}

NativeSocket openSocket(int family, int type) {
	NativeSocket fd = ::socket(family, type, 0);
	if (adopt(fd) == kInvalidFd) failErrno("SocketTransport: socket");
	return fd;
}

void setNonBlocking(uintptr_t fd) {
#if defined(_WIN32)
	u_long mode = 1;
	if (ioctlsocket(native(fd), FIONBIO, &mode) != 0) failErrno("SocketTransport: ioctlsocket");
#else
	const int flags = fcntl(native(fd), F_GETFL, 0);
	if (flags < 0 || fcntl(native(fd), F_SETFL, flags | O_NONBLOCK) < 0) {
		failErrno("SocketTransport: fcntl");
	}
#endif
}

void setOption(uintptr_t fd, int level, int name, int value) {
	const int stored = value;
#if defined(_WIN32)
	const char* data = reinterpret_cast<const char*>(&stored);
#else
	const void* data = &stored;
#endif
	if (setsockopt(native(fd), level, name, data, sizeof(stored)) != 0) {
		failErrno("SocketTransport: setsockopt");
	}
}

struct Resolved {
	sockaddr_storage storage{};
	socklen_t length = 0;
	int family = AF_INET;
};

Resolved resolveNumeric(const std::string& host, uint16_t port, bool allowAny) {
	std::string text = host;
	if (text.empty()) {
		if (!allowAny) throw std::invalid_argument("SocketTransport: empty address");
		text = "0.0.0.0";
	}
	Resolved out;
	if (text == "0.0.0.0") {
		auto* address = reinterpret_cast<sockaddr_in*>(&out.storage);
		std::memset(address, 0, sizeof(*address));
		address->sin_family = AF_INET;
		address->sin_port = htons(port);
		address->sin_addr.s_addr = htonl(INADDR_ANY);
		out.length = sizeof(sockaddr_in);
		out.family = AF_INET;
		return out;
	}
	if (text == "::") {
		auto* address = reinterpret_cast<sockaddr_in6*>(&out.storage);
		std::memset(address, 0, sizeof(*address));
		address->sin6_family = AF_INET6;
		address->sin6_port = htons(port);
		address->sin6_addr = in6addr_any;
		out.length = sizeof(sockaddr_in6);
		out.family = AF_INET6;
		return out;
	}
	sockaddr_in ipv4{};
	if (inet_pton(AF_INET, text.c_str(), &ipv4.sin_addr) == 1) {
		ipv4.sin_family = AF_INET;
		ipv4.sin_port = htons(port);
		std::memcpy(&out.storage, &ipv4, sizeof(ipv4));
		out.length = sizeof(ipv4);
		out.family = AF_INET;
		return out;
	}
	sockaddr_in6 ipv6{};
	if (inet_pton(AF_INET6, text.c_str(), &ipv6.sin6_addr) == 1) {
		ipv6.sin6_family = AF_INET6;
		ipv6.sin6_port = htons(port);
		std::memcpy(&out.storage, &ipv6, sizeof(ipv6));
		out.length = sizeof(ipv6);
		out.family = AF_INET6;
		return out;
	}
	throw std::runtime_error("SocketTransport: address must be numeric, got '" + host + "'");
}

NetAddress addressFrom(const sockaddr_storage& storage) {
	char text[INET6_ADDRSTRLEN] = {};
	NetAddress address;
	if (storage.ss_family == AF_INET) {
		const auto* ipv4 = reinterpret_cast<const sockaddr_in*>(&storage);
		inet_ntop(AF_INET, &ipv4->sin_addr, text, sizeof(text));
		address.port = ntohs(ipv4->sin_port);
	} else if (storage.ss_family == AF_INET6) {
		const auto* ipv6 = reinterpret_cast<const sockaddr_in6*>(&storage);
		inet_ntop(AF_INET6, &ipv6->sin6_addr, text, sizeof(text));
		address.port = ntohs(ipv6->sin6_port);
	} else {
		throw std::runtime_error("SocketTransport: unknown address family");
	}
	address.host = text;
	return address;
}

uint16_t portOf(uintptr_t fd) {
	sockaddr_storage storage{};
	socklen_t length = sizeof(storage);
	if (getsockname(native(fd), reinterpret_cast<sockaddr*>(&storage), &length) != 0) {
		failErrno("SocketTransport: getsockname");
	}
	return addressFrom(storage).port;
}

int socketError(uintptr_t fd) {
	int error = 0;
	socklen_t length = sizeof(error);
#if defined(_WIN32)
	char* data = reinterpret_cast<char*>(&error);
#else
	void* data = &error;
#endif
	if (getsockopt(native(fd), SOL_SOCKET, SO_ERROR, data, &length) != 0) return lastError();
	return error;
}

}  // namespace

SocketTransport::SocketTransport() { (void)sizeof(WsaProcess); }

SocketTransport::~SocketTransport() { close(); }

void SocketTransport::ensureIdle() const {
	if (m_listenFd != kInvalidFd || m_connectFd != kInvalidFd || m_udpFd != kInvalidFd ||
		!m_peers.empty()) {
		throw std::logic_error("SocketTransport: already open");
	}
}

void SocketTransport::bindUdp(const std::string& bindAddress, uint16_t port) {
	const Resolved resolved = resolveNumeric(bindAddress, port, true);
	const NativeSocket fd = openSocket(resolved.family, SOCK_DGRAM);
	m_udpFd = adopt(fd);
	setNonBlocking(m_udpFd);
	setOption(m_udpFd, SOL_SOCKET, SO_REUSEADDR, 1);
	if (resolved.family == AF_INET6) setOption(m_udpFd, IPPROTO_IPV6, IPV6_V6ONLY, 0);
	if (::bind(native(m_udpFd), reinterpret_cast<const sockaddr*>(&resolved.storage),
			   resolved.length) != 0) {
		const int error = lastError();
		closeHandle(m_udpFd);
		throw std::runtime_error("SocketTransport: UDP bind (" + std::to_string(error) + ")");
	}
	m_udpPort = portOf(m_udpFd);
}

void SocketTransport::listen(const std::string& bindAddress, uint16_t port) {
	ensureIdle();
	// A member keeps Winsock alive on Windows for the rest of the process
	// once any transport has been constructed. Construction above is enough
	// when the first line of the constructor runs the guard below.
	static WsaProcess wsa;
	(void)wsa;
	const Resolved resolved = resolveNumeric(bindAddress, port, true);
	const NativeSocket fd = openSocket(resolved.family, SOCK_STREAM);
	m_listenFd = adopt(fd);
	try {
		setNonBlocking(m_listenFd);
		setOption(m_listenFd, SOL_SOCKET, SO_REUSEADDR, 1);
		if (resolved.family == AF_INET6) setOption(m_listenFd, IPPROTO_IPV6, IPV6_V6ONLY, 0);
		if (::bind(native(m_listenFd), reinterpret_cast<const sockaddr*>(&resolved.storage),
				   resolved.length) != 0) {
			failErrno("SocketTransport: TCP bind");
		}
		if (::listen(native(m_listenFd), 16) != 0) failErrno("SocketTransport: listen");
		m_tcpPort = portOf(m_listenFd);
		const std::string udpBind = bindAddress.empty() ? std::string("0.0.0.0") : bindAddress;
		bindUdp(udpBind, m_tcpPort);
	} catch (...) {
		close();
		throw;
	}
}

void SocketTransport::connect(const std::string& host, uint16_t port) {
	ensureIdle();
	static WsaProcess wsa;
	(void)wsa;
	const Resolved resolved = resolveNumeric(host, port, false);
	const NativeSocket fd = openSocket(resolved.family, SOCK_STREAM);
	m_connectFd = adopt(fd);
	try {
		setNonBlocking(m_connectFd);
		setOption(m_connectFd, IPPROTO_TCP, TCP_NODELAY, 1);
#if defined(SO_NOSIGPIPE)
		setOption(m_connectFd, SOL_SOCKET, SO_NOSIGPIPE, 1);
#endif
		const int rc = ::connect(native(m_connectFd),
								 reinterpret_cast<const sockaddr*>(&resolved.storage),
								 resolved.length);
		if (rc != 0 && !isInProgress(lastError())) failErrno("SocketTransport: connect");
		const std::string any = resolved.family == AF_INET6 ? std::string("::")
															: std::string("0.0.0.0");
		bindUdp(any, 0);
		if (rc == 0) {
			Peer peer;
			peer.fd = m_connectFd;
			m_connectFd = kInvalidFd;
			peer.id = m_nextPeerId++;
			sockaddr_storage storage{};
			socklen_t length = sizeof(storage);
			if (getpeername(native(peer.fd), reinterpret_cast<sockaddr*>(&storage), &length) ==
				0) {
				peer.address = addressFrom(storage);
			}
			m_peers.push_back(std::move(peer));
			PeerEvent event;
			event.kind = PeerEvent::Kind::Connected;
			event.peerId = m_peers.back().id;
			event.address = m_peers.back().address;
			m_events.push_back(event);
		}
	} catch (...) {
		close();
		throw;
	}
}

bool SocketTransport::isListening() const { return m_listenFd != kInvalidFd; }

bool SocketTransport::isConnected() const {
	return m_listenFd == kInvalidFd && m_connectFd == kInvalidFd && !m_peers.empty();
}

SocketTransport::Peer* SocketTransport::findPeer(uint32_t peerId) {
	for (Peer& peer : m_peers) {
		if (peer.id == peerId && peer.fd != kInvalidFd) return &peer;
	}
	return nullptr;
}

void SocketTransport::closePeer(Peer& peer, bool notify) {
	if (peer.fd == kInvalidFd) return;
	const uint32_t id = peer.id;
	const NetAddress address = peer.address;
	closeHandle(peer.fd);
	peer.outgoing.clear();
	if (notify) {
		PeerEvent event;
		event.kind = PeerEvent::Kind::Disconnected;
		event.peerId = id;
		event.address = address;
		m_events.push_back(event);
	}
}

void SocketTransport::queueOrSend(Peer& peer, const uint8_t* data, size_t size) {
	if (size > 0 && peer.outgoing.size() + size > kMaxOutgoing) {
		closePeer(peer, true);
		throw std::runtime_error("SocketTransport: TCP outbound queue overflow");
	}
	if (size > 0) peer.outgoing.insert(peer.outgoing.end(), data, data + size);
	while (!peer.outgoing.empty() && peer.fd != kInvalidFd) {
		const int sent = ::send(native(peer.fd),
								reinterpret_cast<const char*>(peer.outgoing.data()),
								static_cast<int>(peer.outgoing.size()), sendFlags());
		if (sent > 0) {
			peer.outgoing.erase(peer.outgoing.begin(), peer.outgoing.begin() + sent);
			continue;
		}
		if (isAgain(lastError())) return;
		closePeer(peer, true);
		return;
	}
}

void SocketTransport::sendUdp(const NetAddress& to, const uint8_t* data, size_t size) {
	if (m_udpFd == kInvalidFd) throw std::logic_error("SocketTransport: UDP socket is closed");
	if (size > kMaxDatagram) throw std::invalid_argument("SocketTransport: UDP datagram too large");
	if (size > 0 && data == nullptr) throw std::invalid_argument("SocketTransport: null UDP payload");
	const Resolved resolved = resolveNumeric(to.host, to.port, false);
	const int sent = ::sendto(native(m_udpFd), reinterpret_cast<const char*>(data),
							  static_cast<int>(size), sendFlags(),
							  reinterpret_cast<const sockaddr*>(&resolved.storage),
							  resolved.length);
	if (sent < 0 && !isAgain(lastError())) failErrno("SocketTransport: sendto");
}

void SocketTransport::sendTcp(uint32_t peerId, const uint8_t* data, size_t size) {
	if (size > 0 && data == nullptr) {
		throw std::invalid_argument("SocketTransport: null TCP payload");
	}
	Peer* peer = findPeer(peerId);
	if (peer == nullptr) throw std::invalid_argument("SocketTransport: unknown TCP peer");
	queueOrSend(*peer, data, size);
	m_peers.erase(std::remove_if(m_peers.begin(), m_peers.end(),
								 [](const Peer& item) { return item.fd == kInvalidFd; }),
				  m_peers.end());
}

void SocketTransport::poll() {
	static WsaProcess wsa;
	(void)wsa;
	std::vector<PollFd> fds;
	std::vector<int> slots;
	auto add = [&](uintptr_t fd, short events, int slot) {
		if (fd == kInvalidFd) return;
		PollFd item{};
		item.fd = native(fd);
		item.events = events;
		fds.push_back(item);
		slots.push_back(slot);
	};
	add(m_listenFd, POLLIN, -1);
	add(m_connectFd, POLLOUT, -2);
	add(m_udpFd, POLLIN, -3);
	for (size_t i = 0; i < m_peers.size(); i++) {
		short events = POLLIN;
		if (!m_peers[i].outgoing.empty()) events = static_cast<short>(events | POLLOUT);
		add(m_peers[i].fd, events, static_cast<int>(i));
	}
	if (fds.empty()) return;
	const int ready = pollNative(fds.data(), static_cast<int>(fds.size()));
	if (ready < 0) {
		if (isAgain(lastError())) return;
		failErrno("SocketTransport: poll");
	}
	if (ready == 0) return;

	for (size_t index = 0; index < fds.size(); index++) {
		const short revents = fds[index].revents;
		if (revents == 0) continue;
		const int slot = slots[index];
		if (slot == -2) {
			const int error = socketError(m_connectFd);
			if (error != 0) {
				closeHandle(m_connectFd);
				PeerEvent event;
				event.kind = PeerEvent::Kind::Disconnected;
				m_events.push_back(event);
				continue;
			}
			Peer peer;
			peer.fd = m_connectFd;
			m_connectFd = kInvalidFd;
			peer.id = m_nextPeerId++;
			sockaddr_storage storage{};
			socklen_t length = sizeof(storage);
			if (getpeername(native(peer.fd), reinterpret_cast<sockaddr*>(&storage), &length) ==
				0) {
				peer.address = addressFrom(storage);
			}
			PeerEvent event;
			event.kind = PeerEvent::Kind::Connected;
			event.peerId = peer.id;
			event.address = peer.address;
			m_peers.push_back(std::move(peer));
			m_events.push_back(event);
			continue;
		}
		if (slot == -1) {
			while (m_listenFd != kInvalidFd) {
				sockaddr_storage storage{};
				socklen_t length = sizeof(storage);
				const NativeSocket accepted =
					::accept(native(m_listenFd), reinterpret_cast<sockaddr*>(&storage), &length);
				if (adopt(accepted) == kInvalidFd) break;
				if (m_peers.size() >= kMaxPeers) {
					NativeSocket rejected = accepted;
					closeNative(rejected);
					continue;
				}
				Peer peer;
				peer.fd = adopt(accepted);
				setNonBlocking(peer.fd);
				setOption(peer.fd, IPPROTO_TCP, TCP_NODELAY, 1);
				peer.id = m_nextPeerId++;
				peer.address = addressFrom(storage);
				PeerEvent event;
				event.kind = PeerEvent::Kind::Accepted;
				event.peerId = peer.id;
				event.address = peer.address;
				m_peers.push_back(std::move(peer));
				m_events.push_back(event);
			}
			continue;
		}
		if (slot == -3) {
			while (m_udpFd != kInvalidFd) {
				std::vector<uint8_t> buffer(kMaxDatagram);
				sockaddr_storage storage{};
				socklen_t length = sizeof(storage);
				const int received = ::recvfrom(
					native(m_udpFd), reinterpret_cast<char*>(buffer.data()),
					static_cast<int>(buffer.size()), 0, reinterpret_cast<sockaddr*>(&storage),
					&length);
				if (received < 0) break;
				InboundUdp inbound;
				inbound.from = addressFrom(storage);
				inbound.bytes.assign(buffer.begin(), buffer.begin() + received);
				m_udp.push_back(std::move(inbound));
			}
			continue;
		}
		if (slot < 0 || static_cast<size_t>(slot) >= m_peers.size()) continue;
		Peer& peer = m_peers[static_cast<size_t>(slot)];
		if (peer.fd == kInvalidFd) continue;
		if ((revents & POLLIN) != 0) {
			InboundTcp chunk;
			chunk.peerId = peer.id;
			uint8_t buffer[8192];
			while (peer.fd != kInvalidFd) {
				const int received =
					::recv(native(peer.fd), reinterpret_cast<char*>(buffer), sizeof(buffer), 0);
				if (received > 0) {
					chunk.bytes.insert(chunk.bytes.end(), buffer, buffer + received);
					continue;
				}
				if (received == 0) {
					closePeer(peer, true);
					break;
				}
				if (isAgain(lastError())) break;
				closePeer(peer, true);
				break;
			}
			if (!chunk.bytes.empty()) m_tcp.push_back(std::move(chunk));
		}
		if (peer.fd != kInvalidFd && (revents & POLLOUT) != 0 && !peer.outgoing.empty()) {
			queueOrSend(peer, nullptr, 0);
		}
		if (peer.fd != kInvalidFd && (revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
			closePeer(peer, true);
		}
	}
	m_peers.erase(std::remove_if(m_peers.begin(), m_peers.end(),
								 [](const Peer& peer) { return peer.fd == kInvalidFd; }),
				  m_peers.end());
}

std::vector<InboundUdp> SocketTransport::takeUdp() {
	std::vector<InboundUdp> taken;
	taken.swap(m_udp);
	return taken;
}

std::vector<InboundTcp> SocketTransport::takeTcp() {
	std::vector<InboundTcp> taken;
	taken.swap(m_tcp);
	return taken;
}

std::vector<PeerEvent> SocketTransport::takePeerEvents() {
	std::vector<PeerEvent> taken;
	taken.swap(m_events);
	return taken;
}

void SocketTransport::disconnectPeer(uint32_t peerId) {
	Peer* peer = findPeer(peerId);
	if (peer == nullptr) return;
	closePeer(*peer, true);
	m_peers.erase(std::remove_if(m_peers.begin(), m_peers.end(),
								 [](const Peer& item) { return item.fd == kInvalidFd; }),
				  m_peers.end());
}

void SocketTransport::close() {
	for (Peer& peer : m_peers) closePeer(peer, false);
	m_peers.clear();
	closeHandle(m_listenFd);
	closeHandle(m_connectFd);
	closeHandle(m_udpFd);
	m_tcpPort = 0;
	m_udpPort = 0;
}

}  // namespace bird
