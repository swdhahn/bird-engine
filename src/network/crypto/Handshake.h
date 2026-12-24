#ifndef BIRD_NETWORK_CRYPTO_HANDSHAKE_H
#define BIRD_NETWORK_CRYPTO_HANDSHAKE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <unordered_map>

#include "../socket/NetEndpoint.h"
#include "NetCrypto.h"

namespace bird {

/** Handshake wire version. Peers with another value refuse each other. */
constexpr uint32_t kHandshakeVersion = 3;

/**
 * Handshake overview. All traffic is unreliable; the client retransmits.
 *
 *   client -> server  Hello       version, client nonce, padding
 *   server -> client  Cookie      timestamp and MAC over the client's address
 *   client -> server  KeyRequest  cookie and X-Wing public key, two fragments
 *   server -> client  KeyReply    X-Wing ciphertext, identity key, signature
 *
 * The server keeps no state and performs no public-key operation until a
 * cookie proves that the client owns its address. X-Wing combines X25519 with
 * ML-KEM-768, so recorded traffic stays confidential unless both are broken.
 * The server signs a hash of the whole exchange; both session keys derive from
 * the shared secret and that same hash.
 */
namespace handshake {

constexpr size_t kPublicKeyBytes = 1216;
constexpr size_t kCiphertextBytes = 1120;
constexpr size_t kReplyBytes = kCiphertextBytes + 32 + 64;
constexpr size_t kFragmentCount = 2;
constexpr size_t kFragmentBytes = kPublicKeyBytes / kFragmentCount;
static_assert(kReplyBytes == kPublicKeyBytes, "both directions share one fragment layout");

using Nonce = std::array<uint8_t, 32>;

/** Address-bound proof handed out by the server. */
struct Cookie {
	uint64_t issuedMs = 0;
	std::array<uint8_t, 32> mac{};
};

/** Collects the two fragments of a key message. */
struct Assembly {
	std::array<uint8_t, kPublicKeyBytes> bytes{};
	uint8_t received = 0;

	void store(size_t index, const uint8_t* data);
	bool complete() const {
		return received == (1u << kFragmentCount) - 1u;
	}
};

using SendFunction = std::function<void(const uint8_t* data, size_t size)>;

/** True when the first byte marks a handshake datagram rather than session traffic. */
bool isHandshakePacket(const uint8_t* data, size_t size);

}  // namespace handshake

/** Client side of one connection attempt. Drive with update() and handle(). */
class ClientHandshake {
   public:
	enum class State { AwaitingCookie, AwaitingKey, Established, Failed };
	enum class Failure { None, Timeout, VersionMismatch, IdentityMismatch };

	/**
	 * @param nowSeconds Current clock.
	 * @param timeoutSeconds Time until the attempt fails.
	 * @param expected Known server key. A server presenting another key is refused.
	 *                 When empty, the caller must decide whether to trust
	 *                 serverKey() before sending anything confidential.
	 */
	ClientHandshake(
			double nowSeconds, double timeoutSeconds, std::optional<ServerPublicKey> expected);

	/** Sends or retransmits whatever is due and enforces the timeout. */
	void update(double nowSeconds, const handshake::SendFunction& send);

	/** Processes a datagram from the server. Invalid data is ignored. */
	void handle(const uint8_t* data, size_t size, double nowSeconds);

	State state() const {
		return m_state;
	}
	Failure failure() const {
		return m_failure;
	}

	/** Session keys. @throws std::logic_error unless Established. */
	const SessionKeys& keys() const;
	/** Verified server key. @throws std::logic_error unless Established. */
	const ServerPublicKey& serverKey() const;

   private:
	void fail(Failure failure);
	void finish();
	void sendHello(const handshake::SendFunction& send) const;
	void sendKeyRequest(const handshake::SendFunction& send) const;

	State m_state = State::AwaitingCookie;
	Failure m_failure = Failure::None;
	double m_deadline;
	double m_nextSend;
	double m_cookieReceived = 0.0;
	std::optional<ServerPublicKey> m_expected;
	handshake::Nonce m_nonce{};
	handshake::Cookie m_cookie;
	std::array<uint8_t, handshake::kPublicKeyBytes> m_publicKey{};
	SecretBytes<32> m_secretKey;
	handshake::Assembly m_reply;
	SessionKeys m_keys;
	ServerPublicKey m_serverKey{};
};

/** Limits on work a server performs for clients that have not joined. */
struct HandshakeLimits {
	size_t maxPending = 256;
	size_t maxPendingPerAddress = 8;
	/** Key exchanges per second, with one second of burst. */
	double exchangesPerSecond = 64.0;
	double cookieLifetimeSeconds = 10.0;
};

/** Server side, shared by every client that is still connecting. */
class ServerHandshake {
   public:
	/** @param identity Must outlive this object. */
	explicit ServerHandshake(const ServerIdentity& identity, HandshakeLimits limits = {});

	/**
	 * Processes one handshake datagram and sends any answer to `from`.
	 * @return Fresh session keys the first time an exchange completes. The
	 *         client is then reachable but not yet admitted to the game.
	 */
	std::optional<SessionKeys> handle(const NetEndpoint& from, const uint8_t* data, size_t size,
			double nowSeconds, const handshake::SendFunction& send);

	/** Forgets exchanges older than the cookie lifetime. */
	void expire(double nowSeconds);

	size_t pendingCount() const {
		return m_pending.size();
	}

   private:
	struct Pending {
		handshake::Nonce nonce{};
		double started = 0.0;
		bool answered = false;
		handshake::Assembly assembly;  // the public key, then the cached reply
	};

	std::array<uint8_t, 32> cookieMac(
			const NetEndpoint& from, const handshake::Nonce& nonce, uint64_t issuedMs) const;
	bool cookieValid(const NetEndpoint& from, const handshake::Nonce& nonce,
			const handshake::Cookie& cookie, double nowSeconds) const;
	Pending* admit(const NetEndpoint& from, const handshake::Nonce& nonce, double nowSeconds);
	bool spendExchange(double nowSeconds);

	const ServerIdentity& m_identity;
	HandshakeLimits m_limits;
	SecretBytes<32> m_cookieKey;
	std::unordered_map<NetEndpoint, Pending> m_pending;
	double m_budget;
	double m_budgetUpdated = 0.0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_CRYPTO_HANDSHAKE_H
