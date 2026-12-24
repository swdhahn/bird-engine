#ifndef BIRD_NETWORK_SOCKET_UDPSOCKET_H
#define BIRD_NETWORK_SOCKET_UDPSOCKET_H

#include <cstdint>
#include <string>

#include "NetSocket.h"

namespace bird {

/** Operating-system UDP socket. Unavailable on web builds. */
class UdpSocket final : public NetSocket {
   public:
	/**
	 * Opens and binds a non-blocking socket.
	 * @param bindAddress Numeric address. Empty binds every interface, IPv4 and
	 *                    IPv6 together, falling back to IPv4 when the host lacks IPv6.
	 * @param port Port, or 0 for an ephemeral port.
	 * @throws NetAddressError when `bindAddress` is not numeric.
	 * @throws NetSocketError when the socket cannot be opened or bound, and always
	 *         on web builds.
	 */
	explicit UdpSocket(const std::string& bindAddress = "", uint16_t port = 0);
	~UdpSocket() override;

	UdpSocket(const UdpSocket&) = delete;
	UdpSocket& operator=(const UdpSocket&) = delete;

	bool send(const NetEndpoint& to, const uint8_t* data, size_t size) override;
	bool receive(NetEndpoint& from, uint8_t* buffer, size_t capacity, size_t& size) override;
	/** Permits send() to address every machine of a local network at once. */
	void allowBroadcast();
	/** Waits until a datagram or an error is waiting. @return False after the timeout. */
	bool waitReadable(int milliseconds) const;
	NetEndpoint localEndpoint() const override {
		return m_local;
	}

   private:
	void open(bool ipv6, const NetEndpoint& local, bool dualStack);
	void closeHandle();

	uintptr_t m_handle = static_cast<uintptr_t>(-1);
	bool m_ipv6 = false;
	NetEndpoint m_local;
};

}  // namespace bird

#endif	// BIRD_NETWORK_SOCKET_UDPSOCKET_H
