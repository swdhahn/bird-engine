#ifndef BIRD_NETWORK_SOCKET_THREADEDUDPSOCKET_H
#define BIRD_NETWORK_SOCKET_THREADEDUDPSOCKET_H

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

#include "SpscRing.h"
#include "UdpSocket.h"

namespace bird {

/**
 * UDP socket that receives on a thread of its own, so that a slow frame does
 * not overflow the system's buffer and lose datagrams.
 *
 * The thread moves opaque bytes only: decryption and all interpretation stay
 * with the caller. Sending happens on the calling thread, since that never
 * blocks. Apart from the internal thread, use from one thread.
 */
class ThreadedUdpSocket final : public NetSocket {
   public:
	/** Datagrams held for the caller; more are dropped, as by any full buffer. */
	static constexpr size_t kCapacity = 4096;

	/** Arguments and exceptions as for UdpSocket. */
	explicit ThreadedUdpSocket(const std::string& bindAddress = "", uint16_t port = 0);
	~ThreadedUdpSocket() override;

	ThreadedUdpSocket(const ThreadedUdpSocket&) = delete;
	ThreadedUdpSocket& operator=(const ThreadedUdpSocket&) = delete;

	bool send(const NetEndpoint& to, const uint8_t* data, size_t size) override {
		return m_socket.send(to, data, size);
	}
	bool receive(NetEndpoint& from, uint8_t* buffer, size_t capacity, size_t& size) override;
	NetEndpoint localEndpoint() const override {
		return m_socket.localEndpoint();
	}

   private:
	struct Datagram {
		NetEndpoint from;
		size_t size = 0;
		std::array<uint8_t, kNetMaxDatagram> bytes;
	};

	void receiveLoop();

	UdpSocket m_socket;
	SpscRing<Datagram> m_arrived{kCapacity};
	std::atomic<bool> m_stopping{false};
	std::thread m_thread;  // last: uses everything above
};

}  // namespace bird

#endif	// BIRD_NETWORK_SOCKET_THREADEDUDPSOCKET_H
