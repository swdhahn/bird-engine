#include "SessionRecording.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <utility>

#include "../../platform/Log.h"
#include "../NetErrors.h"
#include "../crypto/Handshake.h"
#include "../wire/NetBuffer.h"

namespace bird {
namespace {

constexpr uint32_t kRecordingVersion = 2;

/** First byte of every entry, together with the values of RecordedEvent::Kind. */
constexpr uint8_t kFrame = 0;
constexpr uint8_t kInput = 6;

ByteWriter beginEntry(uint8_t kind) {
	ByteWriter writer;
	writer.u8(kind);
	return writer;
}
ByteWriter beginEntry(RecordedEvent::Kind kind) {
	return beginEntry(static_cast<uint8_t>(kind));
}

void writeDouble(ByteWriter& writer, double value) {
	uint64_t bits = 0;
	std::memcpy(&bits, &value, sizeof(bits));
	writer.u64(bits);
}
bool readDouble(ByteReader& reader, double& value) {
	uint64_t bits = 0;
	if (!reader.u64(bits)) return false;
	std::memcpy(&value, &bits, sizeof(value));
	return std::isfinite(value);
}

std::vector<uint8_t> remainder(ByteReader& reader) {
	std::vector<uint8_t> bytes(reader.remaining());
	if (!bytes.empty()) reader.bytes(bytes.data(), bytes.size());
	return bytes;
}

bool readEvent(ByteReader& reader, RecordedEvent& event, bool& late) {
	uint8_t channel = 0;
	uint8_t flag = 0;
	switch (event.kind) {
		case RecordedEvent::Kind::Message:
			if (!reader.u32(event.peerId) || !reader.u8(channel) || !reader.u8(event.envelope) ||
					channel > static_cast<uint8_t>(NetChannel::Reliable)) {
				return false;
			}
			event.channel = static_cast<NetChannel>(channel);
			event.bytes = remainder(reader);
			break;
		case RecordedEvent::Kind::Joined:
			if (!reader.u32(event.peerId) || !reader.str16(event.text) ||
					!reader.str16(event.playerId)) {
				return false;
			}
			break;
		case RecordedEvent::Kind::Lost:
			if (!reader.u32(event.peerId) || !reader.str16(event.text)) return false;
			break;
		case RecordedEvent::Kind::Returned:
			if (!reader.u32(event.peerId)) return false;
			break;
		case RecordedEvent::Kind::Left:
			if (!reader.u32(event.peerId) || !reader.u8(flag) || !reader.str16(event.text)) {
				return false;
			}
			late = flag != 0;
			break;
		case RecordedEvent::Kind::Delay:
			if (!reader.u32(event.peerId) || !readDouble(reader, event.seconds)) return false;
			break;
		case RecordedEvent::Kind::Ended:
			if (!reader.str16(event.text)) return false;
			break;
		default:
			return false;
	}
	return reader.exhausted();
}

}  // namespace

SessionRecorder::SessionRecorder(
		const std::string& path, const RecordingHeader& header, uint64_t maxBytes)
	: m_file(std::make_unique<SealedFileWriter>(path, maxBytes)) {
	ServerSettings settings = header.settings;
	settings.passwordHash.clear();
	settings.identityFile.clear();
	settings.banFile.clear();
	settings.whitelistFile.clear();
	settings.directory.clear();
	settings.bindAddress.clear();
	settings.port = std::max<uint16_t>(settings.port, 1);  // 0 chose any port
	ByteWriter entry;
	entry.u32(kRecordingVersion);
	entry.u32(kHandshakeVersion);
	entry.u8(header.hosting ? 1 : 0);
	entry.str16(header.playerName);
	entry.str16(header.playerId);
	entry.str16(settings.toJson());
	store(entry.data());
}

void SessionRecorder::store(const std::vector<uint8_t>& entry) {
	if (!m_file) return;
	std::string failure = "the file has reached its size limit";
	try {
		if (m_file->write(entry.data(), entry.size())) return;
	} catch (const std::exception& error) {
		failure = error.what();
	}
	m_file.reset();
	platform::log(platform::LogLevel::Warning, "The session recording ended: " + failure);
}

void SessionRecorder::frame(double seconds) {
	ByteWriter entry = beginEntry(kFrame);
	writeDouble(entry, seconds);
	store(entry.data());
}

void SessionRecorder::message(
		uint32_t peerId, NetChannel channel, uint8_t envelope, const uint8_t* data, size_t size) {
	ByteWriter entry = beginEntry(RecordedEvent::Kind::Message);
	entry.reserve(size + 7);
	entry.u32(peerId);
	entry.u8(static_cast<uint8_t>(channel));
	entry.u8(envelope);
	if (size > 0) entry.bytes(data, size);
	store(entry.data());
}

void SessionRecorder::joined(
		uint32_t peerId, const std::string& name, const std::string& playerId) {
	ByteWriter entry = beginEntry(RecordedEvent::Kind::Joined);
	entry.u32(peerId);
	entry.str16(name);
	entry.str16(playerId);
	store(entry.data());
}

void SessionRecorder::lost(uint32_t peerId, const std::string& reason) {
	m_delays.erase(peerId);
	ByteWriter entry = beginEntry(RecordedEvent::Kind::Lost);
	entry.u32(peerId);
	entry.str16(reason);
	store(entry.data());
}

void SessionRecorder::returned(uint32_t peerId) {
	ByteWriter entry = beginEntry(RecordedEvent::Kind::Returned);
	entry.u32(peerId);
	store(entry.data());
}

void SessionRecorder::left(uint32_t peerId, const std::string& reason, bool afterReceiving) {
	m_delays.erase(peerId);
	ByteWriter entry = beginEntry(RecordedEvent::Kind::Left);
	entry.u32(peerId);
	entry.u8(afterReceiving ? 1 : 0);
	entry.str16(reason);
	store(entry.data());
}

void SessionRecorder::delay(uint32_t peerId, double seconds) {
	const auto [known, added] = m_delays.try_emplace(peerId, seconds);
	if (!added && known->second == seconds) return;
	known->second = seconds;
	ByteWriter entry = beginEntry(RecordedEvent::Kind::Delay);
	entry.u32(peerId);
	writeDouble(entry, seconds);
	store(entry.data());
}

void SessionRecorder::ended(const std::string& reason) {
	ByteWriter entry = beginEntry(RecordedEvent::Kind::Ended);
	entry.str16(reason);
	store(entry.data());
}

void SessionRecorder::input(uint32_t netId, const uint8_t* bytes, uint16_t bitCount) {
	ByteWriter entry = beginEntry(kInput);
	entry.u32(netId);
	entry.u16(bitCount);
	if (bitCount > 0) entry.bytes(bytes, (bitCount + 7u) / 8u);
	store(entry.data());
}

SessionReplay::SessionReplay(const std::string& path) : m_path(path), m_file(path) {
	std::vector<uint8_t> entry;
	if (!m_file.read(entry)) throw NetError("SessionReplay: " + path + " is empty");
	ByteReader reader(entry.data(), entry.size());
	uint32_t version = 0;
	uint32_t protocol = 0;
	if (!reader.u32(version) || !reader.u32(protocol) || version != kRecordingVersion ||
			protocol != kHandshakeVersion) {
		throw NetError("SessionReplay: " + path + " comes from another version of the engine");
	}
	uint8_t hosting = 0;
	std::string settings;
	if (!reader.u8(hosting) || !reader.str16(m_header.playerName) ||
			!reader.str16(m_header.playerId) || !reader.str16(settings) ||
			!reader.exhausted()) {
		throw NetError("SessionReplay: " + path + " is malformed");
	}
	m_header.hosting = hosting != 0;
	m_header.settings = ServerSettings::fromJson(settings);
}

bool SessionReplay::nextFrame() {
	m_events = std::exchange(m_late, {});
	m_inputs.clear();
	const auto malformed = [this] {
		return NetError("SessionReplay: " + m_path + " is malformed");
	};
	std::vector<uint8_t> entry;
	std::optional<double> begun = std::exchange(m_upcoming, std::nullopt);
	while (m_file.read(entry)) {
		ByteReader reader(entry.data(), entry.size());
		uint8_t kind = 0;
		reader.u8(kind);
		if (kind == kFrame) {
			double seconds = 0.0;
			if (!readDouble(reader, seconds) || !reader.exhausted()) throw malformed();
			if (begun) {
				m_upcoming = seconds;
				break;
			}
			begun = seconds;
			continue;
		}
		if (!begun) throw malformed();
		if (kind == kInput) {
			RecordedInput input;
			if (!reader.u32(input.netId) || !reader.u16(input.bitCount)) throw malformed();
			input.bytes = remainder(reader);
			if (input.bytes.size() != (input.bitCount + 7u) / 8u) throw malformed();
			m_inputs.push_back(std::move(input));
			continue;
		}
		RecordedEvent event;
		event.kind = static_cast<RecordedEvent::Kind>(kind);
		bool late = false;
		if (!readEvent(reader, event, late)) throw malformed();
		(late ? m_late : m_events).push_back(std::move(event));
	}
	if (!begun) return false;
	m_seconds = *begun;
	return true;
}

std::optional<RecordedInput> SessionReplay::takeInput(uint32_t netId) {
	const auto entry = std::find_if(m_inputs.begin(), m_inputs.end(),
			[netId](const RecordedInput& input) { return input.netId == netId; });
	if (entry == m_inputs.end()) return std::nullopt;
	RecordedInput input = std::move(*entry);
	m_inputs.erase(entry);
	return input;
}

}  // namespace bird
