#ifndef BIRD_NETWORK_CONNECTION_NETCONNECTION_H
#define BIRD_NETWORK_CONNECTION_NETCONNECTION_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <vector>

#include "../crypto/NetCrypto.h"
#include "../crypto/SecretString.h"
#include "../socket/NetSocket.h"

namespace bird {

/** Delivery guarantee of one message. */
enum class NetChannel : uint8_t {
	/** May be lost or reordered; never retransmitted. */
	Unreliable,
	/** Arrives exactly once, in send order. */
	Reliable,
};

/** Bandwidth and liveness policy of a connection. Rates are bytes per second. */
struct NetConnectionSettings {
	double minimumRate = 16.0 * 1024.0;
	double initialRate = 128.0 * 1024.0;
	double maximumRate = 512.0 * 1024.0;
	double keepAliveSeconds = 0.25;
	double timeoutSeconds = 10.0;
};

/** Measurements for the statistics overlay and for the clock. */
struct NetStats {
	double rttSeconds = 0.0;
	double rttVariationSeconds = 0.0;
	/** Smoothed fraction of packets lost, in [0, 1]. */
	double packetLoss = 0.0;
	/** Current bandwidth allowance, bytes per second. */
	double sendRate = 0.0;
	uint64_t packetsSent = 0;
	uint64_t packetsReceived = 0;
	uint64_t bytesSent = 0;
	uint64_t bytesReceived = 0;
};

/**
 * One encrypted session with one peer.
 *
 * Every packet acknowledges the 33 newest packets received. A packet carries
 * whole unreliable messages and chunks of the reliable stream; chunks are
 * resent when the packet that carried them is judged lost. Large reliable
 * messages span several chunks and are reassembled in order.
 *
 * Call receive() for each datagram and flush() once per network tick.
 * Single-threaded.
 */
class NetConnection {
   public:
	/** Largest unreliable message. */
	static constexpr size_t kMaxUnreliable = kNetMaxDatagram - SecureChannel::kOverhead - 7 - 3;
	/** Largest reliable message. */
	static constexpr size_t kMaxReliable = 256 * 1024;

	using SendFunction = std::function<void(const uint8_t* data, size_t size)>;
	using MessageHandler =
			std::function<void(NetChannel channel, const uint8_t* data, size_t size)>;

	/** Fate of a tagged unreliable message. */
	struct Outcome {
		uint32_t tag = 0;
		bool delivered = false;
	};

	/** @param send Transmits one datagram to the peer. */
	NetConnection(const SessionKeys& keys, double nowSeconds, const NetConnectionSettings& settings,
			SendFunction send);

	NetConnection(const NetConnection&) = delete;
	NetConnection& operator=(const NetConnection&) = delete;

	/**
	 * Queues a message for the next flush(). A message that exceeds the
	 * bandwidth allowance of that flush is discarded, not delayed.
	 * @param tag When non-zero, takeOutcomes() later reports the message's fate.
	 * @throws std::invalid_argument when `size` is 0 or exceeds kMaxUnreliable.
	 */
	void sendUnreliable(const uint8_t* data, size_t size, uint32_t tag = 0);

	/**
	 * Queues a message for guaranteed, ordered delivery. A peer that leaves
	 * megabytes unacknowledged fails the connection instead of exhausting memory.
	 * @throws std::invalid_argument when `size` is 0 or exceeds kMaxReliable.
	 */
	void sendReliable(const uint8_t* data, size_t size);

	/**
	 * Processes one datagram.
	 * @param handler Receives each completed message. Data is valid only during
	 *                the call. The handler may queue messages.
	 * @return False when the datagram was not an authentic, new packet.
	 */
	bool receive(
			const uint8_t* packet, size_t size, double nowSeconds, const MessageHandler& handler);

	/** Detects losses, then sends queued messages, acknowledgements, and keepalives. */
	void flush(double nowSeconds);

	/**
	 * Bytes of unreliable data the next flush() can carry. Reserves part of the
	 * allowance while reliable data is waiting.
	 */
	size_t unreliableBudget(double nowSeconds) const;

	/** Moves out the fates decided since the previous call. */
	std::vector<Outcome> takeOutcomes();

	/** Changes how long the peer may stay silent. */
	void setTimeout(double seconds) {
		m_settings.timeoutSeconds = seconds;
	}

	/** True once the peer has been silent for the timeout, or broke protocol. */
	bool failed(double nowSeconds) const;
	/** "timeout", "protocol", "overflow", or empty. */
	std::string failureReason(double nowSeconds) const;

	/** True when no reliable data awaits acknowledgement. */
	bool reliableIdle() const {
		return m_outgoing.empty();
	}
	NetStats stats() const;

   private:
	static constexpr size_t kChunkBytes = 1024;
	static constexpr uint64_t kChunkWindow = 256;
	static constexpr size_t kPacketHistory = 1024;
	static constexpr size_t kMaxChunksPerPacket = 16;
	static constexpr size_t kMaxTagsPerPacket = 16;

	// Payloads may carry passwords, so their buffers wipe themselves.
	struct Chunk {
		SecretBuffer bytes;
		bool last = false;
		bool inFlight = false;
		bool acknowledged = false;
	};
	struct UnreliableMessage {
		std::vector<uint8_t> bytes;
		uint32_t tag = 0;
	};
	struct SentPacket {
		uint64_t counter = 0;  // 0 marks a slot whose fate is settled
		double sentAt = 0.0;
		bool lost = false;	// given up, yet its acknowledgement may still come
		std::array<uint64_t, kMaxChunksPerPacket> chunks{};
		std::array<uint32_t, kMaxTagsPerPacket> tags{};
		uint8_t chunkCount = 0;
		uint8_t tagCount = 0;
	};
	struct IncomingChunk {
		SecretBuffer bytes;
		bool last = false;
		bool present = false;
	};

	void applyAcknowledgement(uint16_t ack, uint32_t ackBits, uint8_t delayMs, double nowSeconds);
	void settle(SentPacket& packet, bool delivered);
	void detectLosses(double nowSeconds);
	void updateRtt(double sample);
	void adaptRate(double nowSeconds);
	double retransmitTimeout() const;
	double allowance(double nowSeconds) const;
	void recordReceived(uint64_t counter, double nowSeconds, bool elicitsAck);
	bool acceptChunk(uint16_t wireId, bool last, const uint8_t* data, size_t size,
			const MessageHandler& handler);
	/** Sends one packet. @return False when there was nothing to send. */
	bool sendPacket(double nowSeconds, bool allowMessages);

	SecureChannel m_channel;
	NetConnectionSettings m_settings;
	SendFunction m_send;
	std::string m_failure;

	// Sending
	std::deque<UnreliableMessage> m_unreliable;
	std::deque<Chunk> m_outgoing;  // front has id m_firstOutgoing
	uint64_t m_firstOutgoing = 0;
	size_t m_queuedBytes = 0;
	std::vector<SentPacket> m_history;
	uint64_t m_lastSent = 0;
	uint64_t m_oldestUnsettled = 1;
	uint64_t m_highestAcked = 0;
	double m_lastEliciting;
	std::vector<Outcome> m_outcomes;

	// Receiving
	uint64_t m_highestReceived = 0;
	uint32_t m_receivedBits = 0;
	double m_highestReceivedAt = 0.0;
	double m_lastReceived;
	unsigned m_unacknowledged = 0;
	std::vector<IncomingChunk> m_incoming;
	uint64_t m_nextIncoming = 0;
	SecretBuffer m_assembly;

	// Estimation
	bool m_hasRtt = false;
	double m_rtt = 0.0;
	double m_rttVariation = 0.0;
	double m_loss = 0.0;
	double m_rate;
	double m_budget;
	double m_budgetUpdated;
	double m_rateUpdated;
	unsigned m_periodDelivered = 0;
	unsigned m_periodLost = 0;
	bool m_rateLimited = false;
	NetStats m_totals;
};

}  // namespace bird

#endif	// BIRD_NETWORK_CONNECTION_NETCONNECTION_H
