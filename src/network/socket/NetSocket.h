#ifndef BIRD_NETWORK_SOCKET_NETSOCKET_H
#define BIRD_NETWORK_SOCKET_NETSOCKET_H

#include <cstddef>
#include <cstdint>

#include "NetEndpoint.h"

namespace bird {

/** Largest datagram the engine sends. Fits every common path without IP fragmentation. */
constexpr size_t kNetMaxDatagram = 1200;

/**
 * Non-blocking, unreliable datagram pipe.
 *
 * Datagrams may be lost, duplicated, or reordered. Callers own every buffer,
 * so a steady-state implementation performs no heap allocation.
 */
class NetSocket {
   public:
	virtual ~NetSocket() = default;

	/**
	 * Sends one datagram.
	 * @return False when the datagram was refused locally. Loss in transit is
	 *         never reported, and one unreachable peer never throws.
	 * @throws std::invalid_argument when `data` is null, `size` is 0, or `size`
	 *         exceeds kNetMaxDatagram.
	 */
	virtual bool send(const NetEndpoint& to, const uint8_t* data, size_t size) = 0;

	/**
	 * Receives one datagram when one is ready.
	 * @param from Receives the sender.
	 * @param buffer Destination of at least `capacity` bytes.
	 * @param size Receives the datagram length.
	 * @return False when nothing is waiting.
	 */
	virtual bool receive(NetEndpoint& from, uint8_t* buffer, size_t capacity, size_t& size) = 0;

	/** Advances time-dependent implementations. Real sockets ignore the call. */
	virtual void update(double nowSeconds) {
		(void)nowSeconds;
	}

	/** Address peers use to reach this socket. */
	virtual NetEndpoint localEndpoint() const = 0;
};

/** Shared argument validation for NetSocket::send. @throws std::invalid_argument */
void requireSendable(const uint8_t* data, size_t size);

}  // namespace bird

#endif	// BIRD_NETWORK_SOCKET_NETSOCKET_H
