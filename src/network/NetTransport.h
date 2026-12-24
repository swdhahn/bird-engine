#ifndef BIRD_NETWORK_NETTRANSPORT_H
#define BIRD_NETWORK_NETTRANSPORT_H

#include <cstdint>
#include <vector>

#include "NetTypes.h"

namespace bird {

/** One UDP datagram delivered by a transport. */
struct InboundUdp {
	NetAddress from;
	std::vector<uint8_t> bytes;
};

/** A chunk of TCP bytes from one peer. Chunks are in order, not framed. */
struct InboundTcp {
	uint32_t peerId = 0;
	std::vector<uint8_t> bytes;
};

/** Accept, connect, and disconnect notifications. */
struct PeerEvent {
	enum class Kind { Accepted, Connected, Disconnected };
	Kind kind = Kind::Disconnected;
	uint32_t peerId = 0;
	NetAddress address;
};

/**
 * Non-blocking byte pipe used by NetServer.
 *
 * Implementations run on the main thread. poll() never blocks. Socket and
 * in-memory transports expose the same queues so session tests can inject
 * loss, reorder, and partial reads.
 */
class NetTransport {
   public:
	virtual ~NetTransport() = default;

	/**
	 * Sends one UDP datagram.
	 * @throws std::logic_error when the transport is not bound.
	 * @throws std::invalid_argument when `data` is null and `size` is non-zero,
	 *         or when `size` exceeds 65507.
	 */
	virtual void sendUdp(const NetAddress& to, const uint8_t* data, size_t size) = 0;

	/**
	 * Queues bytes on one TCP peer. The transport drains the queue in poll().
	 * @throws std::invalid_argument when `peerId` is unknown.
	 */
	virtual void sendTcp(uint32_t peerId, const uint8_t* data, size_t size) = 0;

	/** Receives ready sockets or advances the in-memory fault model. */
	virtual void poll() = 0;

	/** Moves received datagrams out of the transport. */
	virtual std::vector<InboundUdp> takeUdp() = 0;

	/** Moves received TCP chunks out of the transport. */
	virtual std::vector<InboundTcp> takeTcp() = 0;

	/** Moves peer lifetime events out of the transport. */
	virtual std::vector<PeerEvent> takePeerEvents() = 0;

	/**
	 * Closes one peer. The listen socket, when there is one, stays open.
	 * A missing peer is ignored so a disconnect racing a recv cannot throw.
	 */
	virtual void disconnectPeer(uint32_t peerId) = 0;

	/** Closes every socket or link. Further sends throw. */
	virtual void close() = 0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_NETTRANSPORT_H
