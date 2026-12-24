#include "NetConnection.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

#include "../wire/BitBuffer.h"

namespace bird {
namespace {

enum class Record : uint8_t { Unreliable = 1, Chunk = 2, Ping = 3 };

constexpr size_t kPayloadBytes = kNetMaxDatagram - SecureChannel::kOverhead;
constexpr size_t kChunkHeaderBytes = 5;
constexpr size_t kUnreliableHeaderBytes = 3;
constexpr uint32_t kLastChunkFlag = 0x8000u;
constexpr size_t kMaxQueuedReliable = 4 * 1024 * 1024;
/** Half the acknowledgement field, so one lost acknowledgement does no harm. */
constexpr unsigned kForcedAckInterval = 16;
constexpr double kInitialTimeout = 0.5;
constexpr double kMinimumTimeout = 0.05;
constexpr double kMaximumTimeout = 1.0;
constexpr double kReorderGrace = 0.01;
constexpr double kBurstSeconds = 0.1;
constexpr double kRatePeriod = 0.5;
constexpr double kCongestedLoss = 0.1;

void requireMessage(const uint8_t* data, size_t size, size_t limit) {
	if (data == nullptr || size == 0 || size > limit) {
		throw std::invalid_argument("NetConnection: message is empty or too large");
	}
}

}  // namespace

NetConnection::NetConnection(const SessionKeys& keys, double nowSeconds,
		const NetConnectionSettings& settings, SendFunction send)
	: m_channel(keys),
	  m_settings(settings),
	  m_send(std::move(send)),
	  m_history(kPacketHistory),
	  m_lastEliciting(nowSeconds - settings.keepAliveSeconds),
	  m_lastReceived(nowSeconds),
	  m_incoming(kChunkWindow),
	  m_rate(settings.initialRate),
	  m_budget(settings.initialRate * kBurstSeconds),
	  m_budgetUpdated(nowSeconds),
	  m_rateUpdated(nowSeconds) {
	if (!m_send || !(settings.minimumRate > 0.0) || settings.initialRate < settings.minimumRate ||
			settings.maximumRate < settings.initialRate || !(settings.keepAliveSeconds > 0.0) ||
			!(settings.timeoutSeconds > 0.0)) {
		throw std::invalid_argument("NetConnection: invalid settings");
	}
}

void NetConnection::sendUnreliable(const uint8_t* data, size_t size, uint32_t tag) {
	requireMessage(data, size, kMaxUnreliable);
	m_unreliable.push_back({std::vector<uint8_t>(data, data + size), tag});
}

void NetConnection::sendReliable(const uint8_t* data, size_t size) {
	requireMessage(data, size, kMaxReliable);
	if (!m_failure.empty()) return;
	if (m_queuedBytes + size > kMaxQueuedReliable) {
		m_failure = "overflow";
		return;
	}
	m_queuedBytes += size;
	for (size_t offset = 0; offset < size; offset += kChunkBytes) {
		const size_t length = std::min(kChunkBytes, size - offset);
		Chunk chunk;
		chunk.bytes.assign(data + offset, data + offset + length);
		chunk.last = offset + length == size;
		m_outgoing.push_back(std::move(chunk));
	}
}

bool NetConnection::receive(
		const uint8_t* packet, size_t size, double nowSeconds, const MessageHandler& handler) {
	if (!m_failure.empty()) return false;
	SecretBytes<kPayloadBytes> payload;
	size_t payloadSize = 0;
	uint64_t counter = 0;
	if (!m_channel.open(packet, size, payload.data(), payload.size(), payloadSize, counter)) {
		return false;
	}
	m_lastReceived = nowSeconds;
	m_totals.packetsReceived++;
	m_totals.bytesReceived += size;

	BitReader reader(payload.data(), payloadSize);
	uint32_t ack = 0;
	uint32_t ackBits = 0;
	uint32_t delayMs = 0;
	if (!reader.bits(ack, 16) || !reader.bits(ackBits, 32) || !reader.bits(delayMs, 8)) {
		m_failure = "protocol";
		return true;
	}
	recordReceived(counter, nowSeconds, reader.remainingBits() > 0);
	applyAcknowledgement(
			static_cast<uint16_t>(ack), ackBits, static_cast<uint8_t>(delayMs), nowSeconds);

	while (reader.remainingBits() > 0) {
		uint32_t kind = 0;
		uint32_t length = 0;
		const uint8_t* data = nullptr;
		bool valid = reader.bits(kind, 8);
		if (valid && kind == static_cast<uint32_t>(Record::Unreliable)) {
			valid = reader.bits(length, 16) && length > 0 && reader.view(data, length);
			if (valid) handler(NetChannel::Unreliable, data, length);
		} else if (valid && kind == static_cast<uint32_t>(Record::Chunk)) {
			uint32_t id = 0;
			valid = reader.bits(id, 16) && reader.bits(length, 16);
			const bool last = (length & kLastChunkFlag) != 0;
			length &= ~kLastChunkFlag;
			valid = valid && length > 0 && length <= kChunkBytes && reader.view(data, length) &&
					acceptChunk(static_cast<uint16_t>(id), last, data, length, handler);
		} else {
			valid = valid && kind == static_cast<uint32_t>(Record::Ping);
		}
		if (!valid) {
			m_failure = "protocol";
			return true;
		}
	}
	// A long burst would push packets out of the acknowledgement field.
	if (m_unacknowledged >= kForcedAckInterval) sendPacket(nowSeconds, false);
	return true;
}

void NetConnection::recordReceived(uint64_t counter, double nowSeconds, bool elicitsAck) {
	if (counter > m_highestReceived) {
		const uint64_t advance = counter - m_highestReceived;
		m_receivedBits = advance >= 32 ? 0 : m_receivedBits << advance;
		if (advance <= 32 && m_highestReceived != 0) m_receivedBits |= 1u << (advance - 1);
		m_highestReceived = counter;
		m_highestReceivedAt = nowSeconds;
	} else if (counter < m_highestReceived && m_highestReceived - counter <= 32) {
		m_receivedBits |= 1u << (m_highestReceived - counter - 1);
	}
	if (elicitsAck) m_unacknowledged++;
}

void NetConnection::applyAcknowledgement(
		uint16_t ack, uint32_t ackBits, uint8_t delayMs, double nowSeconds) {
	const uint64_t distance = (m_lastSent - ack) & 0xffffu;
	if (distance >= m_lastSent) return;	 // nothing acknowledged yet
	const uint64_t newest = m_lastSent - distance;
	SentPacket& newestPacket = m_history[newest % kPacketHistory];
	if (newest > m_highestAcked && newestPacket.counter == newest) {
		// A saturated delay field says only "long ago" and cannot be subtracted.
		if (delayMs < 255) {
			updateRtt(std::max(0.0, nowSeconds - newestPacket.sentAt - delayMs / 1000.0));
		}
	}
	m_highestAcked = std::max(m_highestAcked, newest);
	for (uint64_t offset = 0; offset <= 32 && offset < newest; offset++) {
		if (offset > 0 && (ackBits & (1u << (offset - 1))) == 0) continue;
		SentPacket& packet = m_history[(newest - offset) % kPacketHistory];
		if (packet.counter == newest - offset) settle(packet, true);
	}
}

void NetConnection::settle(SentPacket& packet, bool delivered) {
	for (uint8_t index = 0; index < packet.chunkCount; index++) {
		if (packet.chunks[index] < m_firstOutgoing) continue;
		Chunk& chunk = m_outgoing[static_cast<size_t>(packet.chunks[index] - m_firstOutgoing)];
		chunk.inFlight = false;
		chunk.acknowledged = chunk.acknowledged || delivered;
	}
	while (!m_outgoing.empty() && m_outgoing.front().acknowledged) {
		m_queuedBytes -= m_outgoing.front().bytes.size();
		m_outgoing.pop_front();
		m_firstOutgoing++;
	}
	if (!packet.lost) {
		for (uint8_t index = 0; index < packet.tagCount; index++) {
			m_outcomes.push_back({packet.tags[index], delivered});
		}
		(delivered ? m_periodDelivered : m_periodLost)++;
		m_loss += ((delivered ? 0.0 : 1.0) - m_loss) * 0.05;
	}
	// A round trip that outgrew the timeout shows only in late acknowledgements.
	// Without them the estimate would never recover, nor would the window advance.
	if (delivered) packet.counter = 0;
	packet.lost = !delivered;
}

double NetConnection::retransmitTimeout() const {
	if (!m_hasRtt) return kInitialTimeout;
	return std::clamp(
			m_rtt + 4.0 * m_rttVariation + kReorderGrace, kMinimumTimeout, kMaximumTimeout);
}

void NetConnection::detectLosses(double nowSeconds) {
	const double timeout = retransmitTimeout();
	// Once a newer packet is acknowledged, an older one is probably gone.
	const double overtaken = std::min(timeout, m_rtt * 1.25 + m_rttVariation + kReorderGrace);
	for (uint64_t counter = m_oldestUnsettled; counter <= m_lastSent; counter++) {
		SentPacket& packet = m_history[counter % kPacketHistory];
		if (packet.counter == counter && !packet.lost) {
			const double age = nowSeconds - packet.sentAt;
			const bool lost = age > (counter < m_highestAcked ? overtaken : timeout);
			if (!lost) continue;
			settle(packet, false);
		}
		if (counter == m_oldestUnsettled) m_oldestUnsettled++;
	}
}

void NetConnection::updateRtt(double sample) {
	if (!m_hasRtt) {
		m_hasRtt = true;
		m_rtt = sample;
		m_rttVariation = sample * 0.5;
		return;
	}
	m_rttVariation += (std::fabs(sample - m_rtt) - m_rttVariation) * 0.25;
	m_rtt += (sample - m_rtt) * 0.125;
}

void NetConnection::adaptRate(double nowSeconds) {
	if (nowSeconds - m_rateUpdated < kRatePeriod) return;
	const unsigned total = m_periodDelivered + m_periodLost;
	const double loss = total == 0 ? 0.0 : static_cast<double>(m_periodLost) / total;
	// A handful of packets says nothing about congestion.
	if (total >= 10 && loss > kCongestedLoss) {
		m_rate = std::max(m_settings.minimumRate, m_rate * 0.8);
	} else if (m_rateLimited) {
		m_rate = std::min(m_settings.maximumRate, m_rate * 1.1);
	}
	m_rateUpdated = nowSeconds;
	m_periodDelivered = 0;
	m_periodLost = 0;
	m_rateLimited = false;
}

double NetConnection::allowance(double nowSeconds) const {
	const double refill = std::max(0.0, nowSeconds - m_budgetUpdated) * m_rate;
	const double burst = std::max(m_rate * kBurstSeconds, 2.0 * kNetMaxDatagram);
	return std::min(burst, m_budget + refill);
}

size_t NetConnection::unreliableBudget(double nowSeconds) const {
	const double available = allowance(nowSeconds);
	if (available <= 0.0) return 0;
	return static_cast<size_t>(m_outgoing.empty() ? available : available * 0.5);
}

void NetConnection::flush(double nowSeconds) {
	if (!m_failure.empty()) return;
	detectLosses(nowSeconds);
	adaptRate(nowSeconds);
	m_budget = allowance(nowSeconds);
	m_budgetUpdated = std::max(m_budgetUpdated, nowSeconds);
	while (m_budget > 0.0 && sendPacket(nowSeconds, true)) {
	}
	if (m_budget <= 0.0) m_rateLimited = true;
	if (m_unacknowledged > 0) sendPacket(nowSeconds, false);
	for (const UnreliableMessage& message : m_unreliable) {
		if (message.tag != 0) m_outcomes.push_back({message.tag, false});
	}
	m_unreliable.clear();
}

bool NetConnection::sendPacket(double nowSeconds, bool allowMessages) {
	SecretBytes<kPayloadBytes> payload;
	BitWriter writer(payload.data(), payload.size());
	const double delayMs = (nowSeconds - m_highestReceivedAt) * 1000.0;
	writer.bits(static_cast<uint32_t>(m_highestReceived & 0xffffu), 16);
	writer.bits(m_receivedBits, 32);
	writer.bits(static_cast<uint32_t>(std::clamp(delayMs + 0.5, 0.0, 255.0)), 8);

	SentPacket record;
	bool eliciting = false;
	if (allowMessages) {
		while (!m_unreliable.empty() && record.tagCount < kMaxTagsPerPacket) {
			const UnreliableMessage& message = m_unreliable.front();
			if (kUnreliableHeaderBytes + message.bytes.size() > writer.remainingBits() / 8) break;
			writer.bits(static_cast<uint32_t>(Record::Unreliable), 8);
			writer.bits(static_cast<uint32_t>(message.bytes.size()), 16);
			writer.bytes(message.bytes.data(), message.bytes.size());
			if (message.tag != 0) record.tags[record.tagCount++] = message.tag;
			m_unreliable.pop_front();
			eliciting = true;
		}
		const size_t window = std::min<size_t>(m_outgoing.size(), kChunkWindow);
		for (size_t index = 0; index < window && record.chunkCount < kMaxChunksPerPacket; index++) {
			Chunk& chunk = m_outgoing[index];
			if (chunk.inFlight || chunk.acknowledged) continue;
			if (kChunkHeaderBytes + chunk.bytes.size() > writer.remainingBits() / 8) break;
			const uint64_t id = m_firstOutgoing + index;
			writer.bits(static_cast<uint32_t>(Record::Chunk), 8);
			writer.bits(static_cast<uint32_t>(id & 0xffffu), 16);
			writer.bits(
					static_cast<uint32_t>(chunk.bytes.size()) | (chunk.last ? kLastChunkFlag : 0),
					16);
			writer.bytes(chunk.bytes.data(), chunk.bytes.size());
			chunk.inFlight = true;
			record.chunks[record.chunkCount++] = id;
			eliciting = true;
		}
		if (!eliciting) {
			if (nowSeconds - m_lastEliciting < m_settings.keepAliveSeconds) return false;
			writer.bits(static_cast<uint32_t>(Record::Ping), 8);
			eliciting = true;
		}
	}

	uint8_t datagram[kNetMaxDatagram];
	uint64_t counter = 0;
	const size_t size =
			m_channel.seal(payload.data(), writer.byteCount(), datagram, sizeof(datagram), counter);
	m_lastSent = counter;
	if (eliciting) {
		SentPacket& slot = m_history[counter % kPacketHistory];
		if (slot.counter != 0 && !slot.lost) settle(slot, false);	// history overrun
		record.counter = counter;
		record.sentAt = nowSeconds;
		slot = record;
		m_lastEliciting = nowSeconds;
	}
	m_unacknowledged = 0;
	m_budget -= static_cast<double>(size);
	m_totals.packetsSent++;
	m_totals.bytesSent += size;
	m_send(datagram, size);
	return true;
}

bool NetConnection::acceptChunk(uint16_t wireId, bool last, const uint8_t* data, size_t size,
		const MessageHandler& handler) {
	const auto ahead = static_cast<int16_t>(
			static_cast<uint16_t>(wireId - static_cast<uint16_t>(m_nextIncoming & 0xffffu)));
	if (ahead < 0) return true;	 // an old chunk, retransmitted needlessly
	if (static_cast<uint64_t>(ahead) >= kChunkWindow) return false;
	IncomingChunk& slot = m_incoming[(m_nextIncoming + ahead) % kChunkWindow];
	if (slot.present) return true;
	slot.bytes.assign(data, data + size);
	slot.last = last;
	slot.present = true;

	while (true) {
		IncomingChunk& next = m_incoming[m_nextIncoming % kChunkWindow];
		if (!next.present) return true;
		if (m_assembly.size() + next.bytes.size() > kMaxReliable) return false;
		m_assembly.insert(m_assembly.end(), next.bytes.begin(), next.bytes.end());
		wipeMemory(next.bytes.data(), next.bytes.size());
		const bool complete = next.last;
		next.present = false;
		m_nextIncoming++;
		if (complete) {
			handler(NetChannel::Reliable, m_assembly.data(), m_assembly.size());
			wipeMemory(m_assembly.data(), m_assembly.size());
			m_assembly.clear();
		}
	}
}

std::vector<NetConnection::Outcome> NetConnection::takeOutcomes() {
	std::vector<Outcome> taken;
	taken.swap(m_outcomes);
	return taken;
}

bool NetConnection::failed(double nowSeconds) const {
	return !m_failure.empty() || nowSeconds - m_lastReceived > m_settings.timeoutSeconds;
}

std::string NetConnection::failureReason(double nowSeconds) const {
	if (!m_failure.empty()) return m_failure;
	return failed(nowSeconds) ? "timeout" : "";
}

NetStats NetConnection::stats() const {
	NetStats stats = m_totals;
	stats.rttSeconds = m_rtt;
	stats.rttVariationSeconds = m_rttVariation;
	stats.packetLoss = m_loss;
	stats.sendRate = m_rate;
	return stats;
}

}  // namespace bird
