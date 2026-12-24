#ifndef BIRD_NETWORK_MEMORYTRANSPORT_H
#define BIRD_NETWORK_MEMORYTRANSPORT_H

#include <cstddef>
#include <cstdint>
#include <vector>

#include "NetTransport.h"

namespace bird {

/**
 * In-process transport for tests.
 *
 * pairWith() links two instances. UDP and TCP then cross that link. The
 * receiver applies drop, pairwise reorder, and TCP chunking inside poll(),
 * so a test can script loss without a socket.
 */
class MemoryTransport : public NetTransport {
   public:
	explicit MemoryTransport(std::string name);
	~MemoryTransport() override;

	MemoryTransport(const MemoryTransport&) = delete;
	MemoryTransport& operator=(const MemoryTransport&) = delete;

	/**
	 * Links UDP and TCP in both directions.
	 * Each side observes the other as peer 1.
	 * @throws std::logic_error if either side is already paired.
	 */
	void pairWith(MemoryTransport& other);

	/**
	 * Drops every n-th incoming UDP datagram. Zero disables the drop.
	 * The count includes dropped datagrams.
	 */
	void setIncomingUdpDropEvery(int interval);

	/**
	 * Delivers incoming UDP in swapped pairs. A trailing unpaired datagram
	 * stays pending until another datagram arrives or flushRemainder() runs.
	 */
	void setIncomingUdpReorder(bool enabled);

	/**
	 * Releases at most `bytes` of incoming TCP per poll(). Zero releases the
	 * whole pending buffer.
	 */
	void setIncomingTcpChunk(size_t bytes);

	/** Delivers a trailing reordered datagram that is still waiting for a pair. */
	void flushRemainder();

	void sendUdp(const NetAddress& to, const uint8_t* data, size_t size) override;
	void sendTcp(uint32_t peerId, const uint8_t* data, size_t size) override;
	void poll() override;
	std::vector<InboundUdp> takeUdp() override;
	std::vector<InboundTcp> takeTcp() override;
	std::vector<PeerEvent> takePeerEvents() override;
	void disconnectPeer(uint32_t peerId) override;
	void close() override;

	const std::string& name() const { return m_name; }
	const NetAddress& remoteAddress() const { return m_remote; }

   private:
	void enqueueUdp(std::vector<uint8_t> bytes);
	void enqueueTcp(const uint8_t* data, size_t size);
	void ensureOpen() const;

	std::string m_name;
	MemoryTransport* m_peer = nullptr;
	NetAddress m_local;
	NetAddress m_remote;
	bool m_open = true;
	bool m_announced = false;

	int m_dropEvery = 0;
	int m_udpSeen = 0;
	bool m_reorder = false;
	size_t m_tcpChunk = 0;

	std::vector<std::vector<uint8_t>> m_udpPending;
	std::vector<InboundUdp> m_udpReady;
	std::vector<uint8_t> m_tcpPending;
	std::vector<InboundTcp> m_tcpReady;
	std::vector<PeerEvent> m_events;
};

}  // namespace bird

#endif	// BIRD_NETWORK_MEMORYTRANSPORT_H
