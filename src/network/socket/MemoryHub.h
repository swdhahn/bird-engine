#ifndef BIRD_NETWORK_SOCKET_MEMORYHUB_H
#define BIRD_NETWORK_SOCKET_MEMORYHUB_H

#include <cstdint>
#include <memory>
#include <unordered_map>

#include "NetSocket.h"

namespace bird {

/**
 * In-process network joining any number of sockets.
 *
 * Delivery is immediate, ordered, and lossless; wrap a socket in NetSimulator
 * to add faults. Serves tests and the loopback peer of a listen host. The hub
 * must outlive every socket it opens. Single-threaded.
 */
class MemoryHub {
   public:
	MemoryHub() = default;
	MemoryHub(const MemoryHub&) = delete;
	MemoryHub& operator=(const MemoryHub&) = delete;

	/** Opens a socket with a unique address. Destroying the socket unplugs the address. */
	std::unique_ptr<NetSocket> open();
	/** Opens another port at the address of an earlier socket. */
	std::unique_ptr<NetSocket> openBeside(const NetSocket& neighbour);

   private:
	class Socket;
	std::unordered_map<NetEndpoint, Socket*> m_sockets;
	uint32_t m_nextHost = 1;
};

}  // namespace bird

#endif	// BIRD_NETWORK_SOCKET_MEMORYHUB_H
