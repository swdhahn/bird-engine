#ifndef BIRD_NETWORK_NETTYPES_H
#define BIRD_NETWORK_NETTYPES_H

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "../util/Math.h"

namespace bird {

/** Wire protocol version. Peers reject any other value. */
constexpr uint8_t kNetProtocolVersion = 1;

/** Four ASCII bytes that open every UDP datagram: 'B','I','R','D'. */
constexpr uint8_t kNetMagicBytes[4] = {'B', 'I', 'R', 'D'};

/** Largest TCP body (bytes after the type field) the framer will accept. */
constexpr uint32_t kNetMaxTcpBody = 1u << 20;

/** Session token carried in the welcome message and in every UDP datagram. */
constexpr size_t kNetTokenBytes = 16;
using NetToken = std::array<uint8_t, kNetTokenBytes>;

/** Sentinel controlling peer: the server alone drives the actor. */
constexpr uint32_t kNetNoControllingPeer = 0xffffffffu;

/**
 * Numeric host and port. Host is an IPv4 or IPv6 literal, never a hostname,
 * once the transport has resolved a peer.
 */
struct NetAddress {
	std::string host;
	uint16_t port = 0;

	bool operator==(const NetAddress& other) const {
		return port == other.port && host == other.host;
	}
	bool operator!=(const NetAddress& other) const { return !(*this == other); }
};

/** Unreliable datagram kinds. Values are stable on the wire. */
enum class UdpPacketKind : uint8_t {
	Input = 1,
	Snapshot = 2,
	Ping = 3,
	Pong = 4,
};

/** Reliable message kinds. Values are stable on the wire. */
enum class TcpMessageType : uint16_t {
	Hello = 1,
	Welcome = 2,
	Disconnect = 3,
	Spawn = 4,
	Despawn = 5,
	ReliableState = 6,
	Rpc = 7,
	NamedMessage = 8,
	PeerJoined = 9,
	PeerLeft = 10,
	SceneAssign = 11,
};

/**
 * One client's movement sample. Axes are in [-1, 1]. Yaw is radians in
 * [-pi, pi]. Pitch is radians in [-pi/2, pi/2]. Buttons are game-defined.
 */
struct PeerInput {
	uint32_t tick = 0;
	uint16_t sequence = 0;
	float moveX = 0.0f;
	float moveY = 0.0f;
	float moveZ = 0.0f;
	float yaw = 0.0f;
	float pitch = 0.0f;
	uint32_t buttons = 0;
};

/** One replicated actor inside an absolute snapshot. */
struct SnapshotActor {
	uint32_t netId = 0;
	Vector3 position{0.0f, 0.0f, 0.0f};
	Quaternion rotation{1.0f, 0.0f, 0.0f, 0.0f};
	bool hasVelocity = false;
	Vector3 velocity{0.0f, 0.0f, 0.0f};
};

/** Absolute world snapshot. A dropped datagram never depends on another. */
struct SnapshotPacket {
	uint32_t tick = 0;
	uint16_t sequence = 0;
	std::vector<SnapshotActor> actors;
};

/** UDP keepalive. The token binds the datagram source to a TCP session. */
struct PingPacket {
	uint16_t sequence = 0;
	uint32_t tick = 0;
	NetToken token{};
};

/** First TCP message from a client. */
struct HelloMessage {
	std::string playerName;
	std::string password;
};

/** Server acceptance. The token must prefix later UDP datagrams. */
struct WelcomeMessage {
	uint32_t peerId = 0;
	NetToken token{};
	uint32_t serverTick = 0;
	float interpolationDelay = 0.1f;
	std::string scenePath;
};

/** One complete length-prefixed TCP message. */
struct TcpFrame {
	TcpMessageType type = TcpMessageType::Disconnect;
	std::vector<uint8_t> body;
};

}  // namespace bird

#endif	// BIRD_NETWORK_NETTYPES_H
