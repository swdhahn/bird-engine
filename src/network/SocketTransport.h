#ifndef BIRD_NETWORK_SOCKETTRANSPORT_H
#define BIRD_NETWORK_SOCKETTRANSPORT_H

#include <cstdint>
#include <string>
#include <vector>

#include "NetTransport.h"

namespace bird {

/**
 * Non-blocking TCP plus UDP transport.
 *
 * listen() binds both protocols to the same port. connect() opens a TCP
 * session and a local UDP socket. poll() accepts, completes connects, drains
 * outbound TCP queues, and receives without blocking. The transport is main-
 * thread only. Host strings must be numeric; resolution never touches DNS.
 *
 * Peer ids start at 1 and are not reused for the life of the transport.
 * Peer 0 stays free for a later local listen-host player.
 */
class SocketTransport : public NetTransport {
   public:
	SocketTransport();
	~SocketTransport() override;

	SocketTransport(const SocketTransport&) = delete;
	SocketTransport& operator=(const SocketTransport&) = delete;

	/**
	 * Binds TCP and UDP and listens for TCP connections.
	 * @param bindAddress Numeric address. "0.0.0.0" or empty binds IPv4 any.
	 *                    "::" binds IPv6 any with IPv4-mapped accepts enabled.
	 * @param port Port, or 0 for an ephemeral port shared by both sockets.
	 * @throws std::runtime_error on bind or listen failure.
	 * @throws std::logic_error if the transport is already listening or connected.
	 */
	void listen(const std::string& bindAddress, uint16_t port);

	/**
	 * Starts a non-blocking TCP connect and binds a local UDP socket.
	 * Connected is emitted from poll() after the handshake finishes.
	 * @throws std::runtime_error when the address is not numeric or the connect fails.
	 * @throws std::logic_error if the transport is already active.
	 */
	void connect(const std::string& host, uint16_t port);

	uint16_t boundTcpPort() const { return m_tcpPort; }
	uint16_t boundUdpPort() const { return m_udpPort; }
	bool isListening() const;
	bool isConnected() const;

	void sendUdp(const NetAddress& to, const uint8_t* data, size_t size) override;
	void sendTcp(uint32_t peerId, const uint8_t* data, size_t size) override;
	void poll() override;
	std::vector<InboundUdp> takeUdp() override;
	std::vector<InboundTcp> takeTcp() override;
	std::vector<PeerEvent> takePeerEvents() override;
	void disconnectPeer(uint32_t peerId) override;
	void close() override;

   private:
	struct Peer {
		uintptr_t fd = static_cast<uintptr_t>(-1);
		uint32_t id = 0;
		NetAddress address;
		std::vector<uint8_t> outgoing;
	};

	void ensureIdle() const;
	void bindUdp(const std::string& bindAddress, uint16_t port);
	void closePeer(Peer& peer, bool notify);
	Peer* findPeer(uint32_t peerId);
	void queueOrSend(Peer& peer, const uint8_t* data, size_t size);

	uintptr_t m_listenFd = static_cast<uintptr_t>(-1);
	uintptr_t m_connectFd = static_cast<uintptr_t>(-1);
	uintptr_t m_udpFd = static_cast<uintptr_t>(-1);
	uint16_t m_tcpPort = 0;
	uint16_t m_udpPort = 0;
	uint32_t m_nextPeerId = 1;
	std::vector<Peer> m_peers;
	std::vector<InboundUdp> m_udp;
	std::vector<InboundTcp> m_tcp;
	std::vector<PeerEvent> m_events;
};

}  // namespace bird

#endif	// BIRD_NETWORK_SOCKETTRANSPORT_H
