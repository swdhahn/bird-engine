#ifndef BIRD_NETWORK_NETPROTOCOL_H
#define BIRD_NETWORK_NETPROTOCOL_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "NetTypes.h"

namespace bird {

/**
 * Encodes one input datagram, including the UDP header.
 * Axes and angles are quantized. Non-finite values are rejected.
 *
 * @param input Sample to encode. Tick and sequence are stored in the header.
 * @return Complete datagram.
 * @throws std::invalid_argument if any float is non-finite.
 */
std::vector<uint8_t> encodeInputPacket(const PeerInput& input);

/**
 * Decodes an input datagram.
 * @return False when the magic, version, kind, or length is wrong, or when
 *         a decoded float is non-finite.
 */
bool decodeInputPacket(const uint8_t* data, size_t size, PeerInput& out);

/**
 * Encodes one absolute snapshot datagram, including the UDP header.
 * Rotations are stored as smallest-three int16 components.
 *
 * @throws std::invalid_argument if a position, rotation, or velocity is non-finite.
 */
std::vector<uint8_t> encodeSnapshotPacket(const SnapshotPacket& packet);

/** Decodes an absolute snapshot. Returns false on a truncated or foreign datagram. */
bool decodeSnapshotPacket(const uint8_t* data, size_t size, SnapshotPacket& out);

/** Encodes a ping datagram. `tick` is the client clock sample. */
std::vector<uint8_t> encodePingPacket(const PingPacket& ping);

/** Decodes a ping datagram. */
bool decodePingPacket(const uint8_t* data, size_t size, PingPacket& out);

/** Encodes a pong datagram. `tick` is the server clock sample. */
std::vector<uint8_t> encodePongPacket(const PingPacket& pong);

/** Decodes a pong datagram. */
bool decodePongPacket(const uint8_t* data, size_t size, PingPacket& out);

/** Encodes the body of a Hello message (no TCP length prefix). */
std::vector<uint8_t> encodeHelloBody(const HelloMessage& hello);

/** Decodes a Hello body. */
bool decodeHelloBody(const uint8_t* data, size_t size, HelloMessage& out);

/** Encodes the body of a Welcome message (no TCP length prefix). */
std::vector<uint8_t> encodeWelcomeBody(const WelcomeMessage& welcome);

/** Decodes a Welcome body. */
bool decodeWelcomeBody(const uint8_t* data, size_t size, WelcomeMessage& out);

/** Encodes the body of a Disconnect message. */
std::vector<uint8_t> encodeDisconnectBody(std::string_view reason);

/** Decodes a Disconnect body. */
bool decodeDisconnectBody(const uint8_t* data, size_t size, std::string& reason);

/**
 * Wraps `body` in a length-prefixed TCP frame.
 * Length counts the type field and the body.
 *
 * @throws std::invalid_argument if `body` exceeds kNetMaxTcpBody.
 */
std::vector<uint8_t> encodeTcpFrame(TcpMessageType type, const uint8_t* body,
									size_t size);

/**
 * Reassembles length-prefixed TCP frames from arbitrary socket chunks.
 *
 * A frame whose declared length is below 2 or above kNetMaxTcpBody + 2 marks
 * the framer failed. Further bytes are ignored until reset().
 */
class TcpFramer {
   public:
	/** Appends a socket chunk. Bytes after a failed frame are discarded. */
	void push(const uint8_t* data, size_t size);

	/**
	 * Pops the next complete frame.
	 * @return False when more bytes are required, or when the framer has failed.
	 */
	bool next(TcpFrame& out);

	/** True after a length field that cannot be a legal frame. */
	bool failed() const { return m_failed; }

	/** Clears buffered bytes and the failed flag. */
	void reset();

   private:
	std::vector<uint8_t> m_buffer;
	bool m_failed = false;
};

}  // namespace bird

#endif	// BIRD_NETWORK_NETPROTOCOL_H
