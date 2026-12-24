#include "NetProtocol.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "NetBuffer.h"

namespace bird {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kSqrt2 = 1.41421356237f;
constexpr int16_t kQuantMax = 32767;

bool finite3(const Vector3& v) {
	return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool finiteQuat(const Quaternion& q) {
	return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) &&
		   std::isfinite(q.w);
}

float clampf(float value, float lo, float hi) {
	return std::max(lo, std::min(hi, value));
}

int16_t quantizeSigned(float unit) {
	const float clamped = clampf(unit, -1.0f, 1.0f);
	return static_cast<int16_t>(std::lround(clamped * static_cast<float>(kQuantMax)));
}

float dequantizeSigned(int16_t encoded) {
	return static_cast<float>(encoded) / static_cast<float>(kQuantMax);
}

void writeHeader(ByteWriter& writer, UdpPacketKind kind, uint16_t sequence,
				 uint32_t tick) {
	writer.bytes(kNetMagicBytes, 4);
	writer.u8(kNetProtocolVersion);
	writer.u8(static_cast<uint8_t>(kind));
	writer.u16(sequence);
	writer.u32(tick);
}

bool readHeader(ByteReader& reader, UdpPacketKind expected, uint16_t& sequence,
				uint32_t& tick) {
	uint8_t magic[4] = {};
	if (!reader.bytes(magic, 4)) return false;
	for (int i = 0; i < 4; i++) {
		if (magic[i] != kNetMagicBytes[i]) return false;
	}
	uint8_t version = 0;
	uint8_t kind = 0;
	if (!reader.u8(version) || !reader.u8(kind)) return false;
	if (version != kNetProtocolVersion) return false;
	if (kind != static_cast<uint8_t>(expected)) return false;
	return reader.u16(sequence) && reader.u32(tick);
}

void writeToken(ByteWriter& writer, const NetToken& token) {
	writer.bytes(token.data(), token.size());
}

bool readToken(ByteReader& reader, NetToken& token) {
	return reader.bytes(token.data(), token.size());
}

/**
 * Packs a rotation into three int16 values plus the index of the dropped
 * component. The quaternion is normalized, then the largest component is
 * forced positive and omitted. The other three are scaled by sqrt(2), which
 * maps their legal range onto [-1, 1].
 */
void encodeSmallestThree(Quaternion rotation, int16_t kept[3], uint8_t& dropped) {
	if (!finiteQuat(rotation)) {
		throw std::invalid_argument("encodeSmallestThree: non-finite rotation");
	}
	const float length = std::sqrt(rotation.x * rotation.x + rotation.y * rotation.y +
								   rotation.z * rotation.z + rotation.w * rotation.w);
	if (length < 1.0e-6f) {
		rotation = Quaternion(1.0f, 0.0f, 0.0f, 0.0f);
	} else {
		rotation.x /= length;
		rotation.y /= length;
		rotation.z /= length;
		rotation.w /= length;
	}
	float components[4] = {rotation.x, rotation.y, rotation.z, rotation.w};
	dropped = 0;
	for (uint8_t i = 1; i < 4; i++) {
		if (std::fabs(components[i]) > std::fabs(components[dropped])) dropped = i;
	}
	const float sign = components[dropped] < 0.0f ? -1.0f : 1.0f;
	int slot = 0;
	for (int i = 0; i < 4; i++) {
		if (i == static_cast<int>(dropped)) continue;
		const float mapped = clampf(components[i] * sign * kSqrt2, -1.0f, 1.0f);
		kept[slot++] = quantizeSigned(mapped);
	}
}

Quaternion decodeSmallestThree(const int16_t kept[3], uint8_t dropped) {
	if (dropped > 3) return Quaternion(1.0f, 0.0f, 0.0f, 0.0f);
	float restored[3];
	float sumSquares = 0.0f;
	for (int i = 0; i < 3; i++) {
		restored[i] = dequantizeSigned(kept[i]) / kSqrt2;
		sumSquares += restored[i] * restored[i];
	}
	const float largest = std::sqrt(std::max(0.0f, 1.0f - sumSquares));
	float components[4];
	int slot = 0;
	for (int i = 0; i < 4; i++) {
		if (i == static_cast<int>(dropped)) {
			components[i] = largest;
		} else {
			components[i] = restored[slot++];
		}
	}
	return Quaternion(components[3], components[0], components[1], components[2]);
}

bool present(const uint8_t* data, size_t size) { return data != nullptr && size > 0; }

void requireFiniteInput(const PeerInput& input) {
	if (!std::isfinite(input.moveX) || !std::isfinite(input.moveY) ||
		!std::isfinite(input.moveZ) || !std::isfinite(input.yaw) ||
		!std::isfinite(input.pitch)) {
		throw std::invalid_argument("encodeInputPacket: non-finite input");
	}
}

}  // namespace

std::vector<uint8_t> encodeInputPacket(const PeerInput& input) {
	requireFiniteInput(input);
	ByteWriter writer;
	writer.reserve(32);
	writeHeader(writer, UdpPacketKind::Input, input.sequence, input.tick);
	writer.i16(quantizeSigned(input.moveX));
	writer.i16(quantizeSigned(input.moveY));
	writer.i16(quantizeSigned(input.moveZ));
	writer.i16(quantizeSigned(input.yaw / kPi));
	writer.i16(quantizeSigned(input.pitch / (kPi * 0.5f)));
	writer.u32(input.buttons);
	return writer.take();
}

bool decodeInputPacket(const uint8_t* data, size_t size, PeerInput& out) {
	if (!present(data, size)) return false;
	ByteReader reader(data, size);
	uint16_t sequence = 0;
	uint32_t tick = 0;
	if (!readHeader(reader, UdpPacketKind::Input, sequence, tick)) return false;
	int16_t moveX = 0, moveY = 0, moveZ = 0, yaw = 0, pitch = 0;
	uint32_t buttons = 0;
	if (!reader.i16(moveX) || !reader.i16(moveY) || !reader.i16(moveZ) ||
		!reader.i16(yaw) || !reader.i16(pitch) || !reader.u32(buttons) ||
		!reader.exhausted()) {
		return false;
	}
	out.tick = tick;
	out.sequence = sequence;
	out.moveX = dequantizeSigned(moveX);
	out.moveY = dequantizeSigned(moveY);
	out.moveZ = dequantizeSigned(moveZ);
	out.yaw = dequantizeSigned(yaw) * kPi;
	out.pitch = dequantizeSigned(pitch) * (kPi * 0.5f);
	out.buttons = buttons;
	return true;
}

std::vector<uint8_t> encodeSnapshotPacket(const SnapshotPacket& packet) {
	if (packet.actors.size() > 65535u) {
		throw std::invalid_argument("encodeSnapshotPacket: too many actors");
	}
	ByteWriter writer;
	writer.reserve(16 + packet.actors.size() * 40);
	writeHeader(writer, UdpPacketKind::Snapshot, packet.sequence, packet.tick);
	writer.u16(static_cast<uint16_t>(packet.actors.size()));
	for (const SnapshotActor& actor : packet.actors) {
		if (!finite3(actor.position) || !finiteQuat(actor.rotation) ||
			(actor.hasVelocity && !finite3(actor.velocity))) {
			throw std::invalid_argument("encodeSnapshotPacket: non-finite actor");
		}
		int16_t kept[3] = {};
		uint8_t dropped = 0;
		encodeSmallestThree(actor.rotation, kept, dropped);
		uint8_t flags = static_cast<uint8_t>(dropped << 1);
		if (actor.hasVelocity) flags = static_cast<uint8_t>(flags | 0x1u);
		writer.u32(actor.netId);
		writer.u8(flags);
		writer.f32(actor.position.x);
		writer.f32(actor.position.y);
		writer.f32(actor.position.z);
		writer.i16(kept[0]);
		writer.i16(kept[1]);
		writer.i16(kept[2]);
		if (actor.hasVelocity) {
			writer.f32(actor.velocity.x);
			writer.f32(actor.velocity.y);
			writer.f32(actor.velocity.z);
		}
	}
	return writer.take();
}

bool decodeSnapshotPacket(const uint8_t* data, size_t size, SnapshotPacket& out) {
	if (!present(data, size)) return false;
	ByteReader reader(data, size);
	uint16_t sequence = 0;
	uint32_t tick = 0;
	if (!readHeader(reader, UdpPacketKind::Snapshot, sequence, tick)) return false;
	uint16_t count = 0;
	if (!reader.u16(count)) return false;
	SnapshotPacket decoded;
	decoded.tick = tick;
	decoded.sequence = sequence;
	decoded.actors.reserve(count);
	for (uint16_t i = 0; i < count; i++) {
		SnapshotActor actor;
		uint32_t netId = 0;
		uint8_t flags = 0;
		if (!reader.u32(netId) || !reader.u8(flags) || !reader.f32(actor.position.x) ||
			!reader.f32(actor.position.y) || !reader.f32(actor.position.z)) {
			return false;
		}
		int16_t kept[3] = {};
		if (!reader.i16(kept[0]) || !reader.i16(kept[1]) || !reader.i16(kept[2])) {
			return false;
		}
		const uint8_t dropped = static_cast<uint8_t>((flags >> 1) & 0x3u);
		actor.hasVelocity = (flags & 0x1u) != 0;
		if (actor.hasVelocity) {
			if (!reader.f32(actor.velocity.x) || !reader.f32(actor.velocity.y) ||
				!reader.f32(actor.velocity.z)) {
				return false;
			}
			if (!finite3(actor.velocity)) return false;
		}
		if (!finite3(actor.position)) return false;
		actor.netId = netId;
		actor.rotation = decodeSmallestThree(kept, dropped);
		if (!finiteQuat(actor.rotation)) return false;
		decoded.actors.push_back(actor);
	}
	if (!reader.exhausted()) return false;
	out = std::move(decoded);
	return true;
}

std::vector<uint8_t> encodePingPacket(const PingPacket& ping) {
	ByteWriter writer;
	writeHeader(writer, UdpPacketKind::Ping, ping.sequence, ping.tick);
	writeToken(writer, ping.token);
	return writer.take();
}

bool decodePingPacket(const uint8_t* data, size_t size, PingPacket& out) {
	if (!present(data, size)) return false;
	ByteReader reader(data, size);
	PingPacket decoded;
	if (!readHeader(reader, UdpPacketKind::Ping, decoded.sequence, decoded.tick)) {
		return false;
	}
	if (!readToken(reader, decoded.token) || !reader.exhausted()) return false;
	out = decoded;
	return true;
}

std::vector<uint8_t> encodePongPacket(const PingPacket& pong) {
	ByteWriter writer;
	writeHeader(writer, UdpPacketKind::Pong, pong.sequence, pong.tick);
	writeToken(writer, pong.token);
	return writer.take();
}

bool decodePongPacket(const uint8_t* data, size_t size, PingPacket& out) {
	if (!present(data, size)) return false;
	ByteReader reader(data, size);
	PingPacket decoded;
	if (!readHeader(reader, UdpPacketKind::Pong, decoded.sequence, decoded.tick)) {
		return false;
	}
	if (!readToken(reader, decoded.token) || !reader.exhausted()) return false;
	out = decoded;
	return true;
}

std::vector<uint8_t> encodeHelloBody(const HelloMessage& hello) {
	ByteWriter writer;
	writer.u8(kNetProtocolVersion);
	writer.str16(hello.playerName);
	writer.str16(hello.password);
	return writer.take();
}

bool decodeHelloBody(const uint8_t* data, size_t size, HelloMessage& out) {
	if (!present(data, size)) return false;
	ByteReader reader(data, size);
	uint8_t version = 0;
	HelloMessage decoded;
	if (!reader.u8(version) || version != kNetProtocolVersion) return false;
	if (!reader.str16(decoded.playerName) || !reader.str16(decoded.password) ||
		!reader.exhausted()) {
		return false;
	}
	out = std::move(decoded);
	return true;
}

std::vector<uint8_t> encodeWelcomeBody(const WelcomeMessage& welcome) {
	if (!std::isfinite(welcome.interpolationDelay) || welcome.interpolationDelay < 0.0f) {
		throw std::invalid_argument("encodeWelcomeBody: invalid interpolation delay");
	}
	ByteWriter writer;
	writer.u32(welcome.peerId);
	writeToken(writer, welcome.token);
	writer.u32(welcome.serverTick);
	writer.f32(welcome.interpolationDelay);
	writer.str16(welcome.scenePath);
	return writer.take();
}

bool decodeWelcomeBody(const uint8_t* data, size_t size, WelcomeMessage& out) {
	if (!present(data, size)) return false;
	ByteReader reader(data, size);
	WelcomeMessage decoded;
	if (!reader.u32(decoded.peerId) || !readToken(reader, decoded.token) ||
		!reader.u32(decoded.serverTick) || !reader.f32(decoded.interpolationDelay) ||
		!reader.str16(decoded.scenePath) || !reader.exhausted()) {
		return false;
	}
	if (!std::isfinite(decoded.interpolationDelay) || decoded.interpolationDelay < 0.0f) {
		return false;
	}
	out = std::move(decoded);
	return true;
}

std::vector<uint8_t> encodeDisconnectBody(std::string_view reason) {
	ByteWriter writer;
	writer.str16(reason);
	return writer.take();
}

bool decodeDisconnectBody(const uint8_t* data, size_t size, std::string& reason) {
	if (!present(data, size)) return false;
	ByteReader reader(data, size);
	std::string decoded;
	if (!reader.str16(decoded) || !reader.exhausted()) return false;
	reason = std::move(decoded);
	return true;
}

std::vector<uint8_t> encodeTcpFrame(TcpMessageType type, const uint8_t* body, size_t size) {
	if (size > kNetMaxTcpBody) {
		throw std::invalid_argument("encodeTcpFrame: body exceeds kNetMaxTcpBody");
	}
	ByteWriter writer;
	writer.reserve(6 + size);
	writer.u32(static_cast<uint32_t>(size + 2));
	writer.u16(static_cast<uint16_t>(type));
	if (size > 0) {
		if (body == nullptr) {
			throw std::invalid_argument("encodeTcpFrame: null body");
		}
		writer.bytes(body, size);
	}
	return writer.take();
}

void TcpFramer::push(const uint8_t* data, size_t size) {
	if (m_failed || data == nullptr || size == 0) return;
	m_buffer.insert(m_buffer.end(), data, data + size);
}

bool TcpFramer::next(TcpFrame& out) {
	if (m_failed || m_buffer.size() < 4) return false;
	const uint32_t length = static_cast<uint32_t>(m_buffer[0]) |
							(static_cast<uint32_t>(m_buffer[1]) << 8) |
							(static_cast<uint32_t>(m_buffer[2]) << 16) |
							(static_cast<uint32_t>(m_buffer[3]) << 24);
	if (length < 2 || length > kNetMaxTcpBody + 2) {
		m_failed = true;
		m_buffer.clear();
		return false;
	}
	if (m_buffer.size() < static_cast<size_t>(length) + 4) return false;
	const uint16_t type = static_cast<uint16_t>(m_buffer[4] |
												 (static_cast<uint16_t>(m_buffer[5]) << 8));
	TcpFrame frame;
	frame.type = static_cast<TcpMessageType>(type);
	frame.body.assign(m_buffer.begin() + 6, m_buffer.begin() + 4 + length);
	m_buffer.erase(m_buffer.begin(), m_buffer.begin() + 4 + length);
	out = std::move(frame);
	return true;
}

void TcpFramer::reset() {
	m_buffer.clear();
	m_failed = false;
}

}  // namespace bird
