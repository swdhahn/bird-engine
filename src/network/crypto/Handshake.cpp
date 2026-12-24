#include "Handshake.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "../NetBuffer.h"
#include "../NetErrors.h"
#include "Sodium.h"

namespace bird {
namespace {

using namespace handshake;

static_assert(crypto_kem_xwing_PUBLICKEYBYTES == kPublicKeyBytes, "X-Wing public key size");
static_assert(crypto_kem_xwing_CIPHERTEXTBYTES == kCiphertextBytes, "X-Wing ciphertext size");
static_assert(crypto_kem_xwing_SECRETKEYBYTES == 32, "X-Wing secret key size");
static_assert(crypto_kem_xwing_SHAREDSECRETBYTES == 32, "X-Wing shared secret size");
static_assert(SecureChannel::kPacketKind == 5, "kinds 1 to 4 and 6 belong to the handshake");

enum class Kind : uint8_t {
	Hello = 1,
	Cookie = 2,
	KeyRequest = 3,
	KeyReply = 4,
	VersionMismatch = 6,
};

/** Signature scheme carried in the transcript; a post-quantum hybrid takes the next value. */
constexpr uint8_t kSchemeEd25519 = 1;

/** Every server answer to a Hello is shorter, so spoofed Hellos cannot be amplified. */
constexpr size_t kHelloBytes = 128;
constexpr double kResendSeconds = 0.25;
/** A client asks for a new cookie well before the server would refuse the old one. */
constexpr double kCookieRefreshSeconds = 4.0;

using Digest = std::array<uint8_t, 32>;

/** Hash of the whole exchange. Signing and key derivation both bind to this value. */
Digest transcriptOf(const Nonce& nonce, const uint8_t* publicKey, const uint8_t* ciphertext,
		const ServerPublicKey& identity) {
	static constexpr char kDomain[] = "bird-engine network handshake";
	const uint8_t parameters[5] = {static_cast<uint8_t>(kHandshakeVersion),
			static_cast<uint8_t>(kHandshakeVersion >> 8),
			static_cast<uint8_t>(kHandshakeVersion >> 16),
			static_cast<uint8_t>(kHandshakeVersion >> 24), kSchemeEd25519};
	Digest digest{};
	crypto_generichash_state state;
	crypto_generichash_init(&state, nullptr, 0, digest.size());
	// Every field has a fixed length, so concatenation is unambiguous.
	crypto_generichash_update(&state, reinterpret_cast<const uint8_t*>(kDomain), sizeof(kDomain));
	crypto_generichash_update(&state, parameters, sizeof(parameters));
	crypto_generichash_update(&state, nonce.data(), nonce.size());
	crypto_generichash_update(&state, publicKey, kPublicKeyBytes);
	crypto_generichash_update(&state, ciphertext, kCiphertextBytes);
	crypto_generichash_update(&state, identity.data(), identity.size());
	crypto_generichash_final(&state, digest.data(), digest.size());
	return digest;
}

/** Prefixes the transcript so a signature is meaningless in any other protocol. */
std::array<uint8_t, 64> signedMessage(const Digest& transcript) {
	static constexpr char kContext[33] = "bird-engine server signature v2.";
	std::array<uint8_t, 64> message{};
	std::memcpy(message.data(), kContext, 32);
	std::memcpy(message.data() + 32, transcript.data(), transcript.size());
	return message;
}

SessionKeys deriveKeys(const SecretBytes<32>& shared, const Digest& transcript, bool isServer) {
	static constexpr char kContext[crypto_kdf_CONTEXTBYTES + 1] = "BirdNet2";
	SecretBytes<32> root;
	static_assert(crypto_kdf_KEYBYTES == 32, "KDF key size");
	crypto_generichash(root.data(), root.size(), transcript.data(), transcript.size(),
			shared.data(), shared.size());
	SessionKeys keys;
	SecretBytes<32>& clientToServer = isServer ? keys.receive : keys.send;
	SecretBytes<32>& serverToClient = isServer ? keys.send : keys.receive;
	crypto_kdf_derive_from_key(clientToServer.data(), 32, 1, kContext, root.data());
	crypto_kdf_derive_from_key(serverToClient.data(), 32, 2, kContext, root.data());
	return keys;
}

void writeU64(ByteWriter& writer, uint64_t value) {
	writer.u32(static_cast<uint32_t>(value));
	writer.u32(static_cast<uint32_t>(value >> 32));
}

bool readU64(ByteReader& reader, uint64_t& out) {
	uint32_t low = 0;
	uint32_t high = 0;
	if (!reader.u32(low) || !reader.u32(high)) return false;
	out = (static_cast<uint64_t>(high) << 32) | low;
	return true;
}

ByteWriter beginPacket(Kind kind) {
	ByteWriter writer;
	writer.reserve(kFragmentBytes + 96);
	writer.u8(static_cast<uint8_t>(kind));
	return writer;
}

void sendPacket(const SendFunction& send, const ByteWriter& writer) {
	send(writer.data().data(), writer.data().size());
}

bool readFragment(ByteReader& reader, Assembly& assembly) {
	uint8_t index = 0;
	std::array<uint8_t, kFragmentBytes> chunk{};
	if (!reader.u8(index) || index >= kFragmentCount || !reader.bytes(chunk.data(), chunk.size()) ||
			!reader.exhausted()) {
		return false;
	}
	assembly.store(index, chunk.data());
	return true;
}

uint64_t toMilliseconds(double seconds) {
	return static_cast<uint64_t>(std::max(0.0, seconds) * 1000.0);
}

}  // namespace

void Assembly::store(size_t index, const uint8_t* data) {
	std::memcpy(bytes.data() + index * kFragmentBytes, data, kFragmentBytes);
	received = static_cast<uint8_t>(received | (1u << index));
}

bool handshake::isHandshakePacket(const uint8_t* data, size_t size) {
	return data != nullptr && size > 0 && data[0] >= 1 && data[0] <= 6 &&
		   data[0] != SecureChannel::kPacketKind;
}

ClientHandshake::ClientHandshake(
		double nowSeconds, double timeoutSeconds, std::optional<ServerPublicKey> expected)
	: m_deadline(nowSeconds + timeoutSeconds), m_nextSend(nowSeconds), m_expected(expected) {
	randomBytes(m_nonce.data(), m_nonce.size());
	if (crypto_kem_xwing_keypair(m_publicKey.data(), m_secretKey.data()) != 0) {
		throw NetCryptoError("ClientHandshake: key generation failed");
	}
}

const SessionKeys& ClientHandshake::keys() const {
	if (m_state != State::Established) throw std::logic_error("ClientHandshake: not established");
	return m_keys;
}

const ServerPublicKey& ClientHandshake::serverKey() const {
	if (m_state != State::Established) throw std::logic_error("ClientHandshake: not established");
	return m_serverKey;
}

void ClientHandshake::fail(Failure failure) {
	m_state = State::Failed;
	m_failure = failure;
}

void ClientHandshake::update(double nowSeconds, const SendFunction& send) {
	if (m_state == State::Established || m_state == State::Failed) return;
	if (nowSeconds >= m_deadline) {
		fail(Failure::Timeout);
		return;
	}
	if (m_state == State::AwaitingKey && nowSeconds - m_cookieReceived > kCookieRefreshSeconds) {
		m_state = State::AwaitingCookie;
		m_nextSend = nowSeconds;
	}
	if (nowSeconds < m_nextSend) return;
	m_nextSend = nowSeconds + kResendSeconds;
	if (m_state == State::AwaitingCookie) {
		sendHello(send);
	} else {
		sendKeyRequest(send);
	}
}

void ClientHandshake::sendHello(const SendFunction& send) const {
	ByteWriter writer = beginPacket(Kind::Hello);
	writer.u32(kHandshakeVersion);
	writer.bytes(m_nonce.data(), m_nonce.size());
	while (writer.data().size() < kHelloBytes) writer.u8(0);
	sendPacket(send, writer);
}

void ClientHandshake::sendKeyRequest(const SendFunction& send) const {
	for (size_t index = 0; index < kFragmentCount; index++) {
		ByteWriter writer = beginPacket(Kind::KeyRequest);
		writer.bytes(m_nonce.data(), m_nonce.size());
		writeU64(writer, m_cookie.issuedMs);
		writer.bytes(m_cookie.mac.data(), m_cookie.mac.size());
		writer.u8(static_cast<uint8_t>(index));
		writer.bytes(m_publicKey.data() + index * kFragmentBytes, kFragmentBytes);
		sendPacket(send, writer);
	}
}

void ClientHandshake::handle(const uint8_t* data, size_t size, double nowSeconds) {
	if (m_state == State::Established || m_state == State::Failed || data == nullptr) return;
	ByteReader reader(data, size);
	uint8_t kind = 0;
	Nonce nonce{};
	// The echoed nonce proves that the sender saw this client's request.
	if (!reader.u8(kind) || !reader.bytes(nonce.data(), nonce.size()) || nonce != m_nonce) return;

	if (kind == static_cast<uint8_t>(Kind::VersionMismatch)) {
		uint32_t version = 0;
		if (reader.u32(version) && reader.exhausted() && version != kHandshakeVersion) {
			fail(Failure::VersionMismatch);
		}
		return;
	}
	if (kind == static_cast<uint8_t>(Kind::Cookie) && m_state == State::AwaitingCookie) {
		Cookie cookie;
		if (!readU64(reader, cookie.issuedMs) ||
				!reader.bytes(cookie.mac.data(), cookie.mac.size()) || !reader.exhausted()) {
			return;
		}
		m_cookie = cookie;
		m_cookieReceived = nowSeconds;
		m_state = State::AwaitingKey;
		m_nextSend = nowSeconds;
		return;
	}
	// A reply may still arrive after the client has gone back for a fresh cookie.
	if (kind == static_cast<uint8_t>(Kind::KeyReply) && readFragment(reader, m_reply) &&
			m_reply.complete()) {
		finish();
	}
}

void ClientHandshake::finish() {
	const uint8_t* ciphertext = m_reply.bytes.data();
	ServerPublicKey identity{};
	ServerSignature signature{};
	std::memcpy(identity.data(), ciphertext + kCiphertextBytes, identity.size());
	std::memcpy(
			signature.data(), ciphertext + kCiphertextBytes + identity.size(), signature.size());
	m_reply.received = 0;  // a corrupted reply is discarded and requested again

	const Digest transcript = transcriptOf(m_nonce, m_publicKey.data(), ciphertext, identity);
	const std::array<uint8_t, 64> message = signedMessage(transcript);
	if (!verifySignature(identity, message.data(), message.size(), signature)) return;
	if (m_expected.has_value() && *m_expected != identity) {
		fail(Failure::IdentityMismatch);
		return;
	}
	SecretBytes<32> shared;
	if (crypto_kem_xwing_dec(shared.data(), ciphertext, m_secretKey.data()) != 0) return;
	m_keys = deriveKeys(shared, transcript, false);
	m_serverKey = identity;
	wipeMemory(m_secretKey.data(), m_secretKey.size());
	m_state = State::Established;
}

ServerHandshake::ServerHandshake(const ServerIdentity& identity, HandshakeLimits limits)
	: m_identity(identity), m_limits(limits), m_budget(limits.exchangesPerSecond) {
	randomBytes(m_cookieKey.data(), m_cookieKey.size());
}

std::array<uint8_t, 32> ServerHandshake::cookieMac(
		const NetEndpoint& from, const Nonce& nonce, uint64_t issuedMs) const {
	ByteWriter writer;
	writer.bytes(from.address.data(), from.address.size());
	writer.u16(from.port);
	writeU64(writer, issuedMs);
	writer.bytes(nonce.data(), nonce.size());
	std::array<uint8_t, 32> mac{};
	crypto_generichash(mac.data(), mac.size(), writer.data().data(), writer.data().size(),
			m_cookieKey.data(), m_cookieKey.size());
	return mac;
}

bool ServerHandshake::cookieValid(const NetEndpoint& from, const Nonce& nonce, const Cookie& cookie,
		double nowSeconds) const {
	const uint64_t now = toMilliseconds(nowSeconds);
	if (cookie.issuedMs > now ||
			now - cookie.issuedMs > toMilliseconds(m_limits.cookieLifetimeSeconds)) {
		return false;
	}
	const std::array<uint8_t, 32> expected = cookieMac(from, nonce, cookie.issuedMs);
	return sodium_memcmp(expected.data(), cookie.mac.data(), expected.size()) == 0;
}

bool ServerHandshake::spendExchange(double nowSeconds) {
	const double elapsed = std::max(0.0, nowSeconds - m_budgetUpdated);
	m_budgetUpdated = nowSeconds;
	m_budget =
			std::min(m_limits.exchangesPerSecond, m_budget + elapsed * m_limits.exchangesPerSecond);
	if (m_budget < 1.0) return false;
	m_budget -= 1.0;
	return true;
}

void ServerHandshake::expire(double nowSeconds) {
	for (auto entry = m_pending.begin(); entry != m_pending.end();) {
		const bool old = nowSeconds - entry->second.started > m_limits.cookieLifetimeSeconds;
		entry = old ? m_pending.erase(entry) : std::next(entry);
	}
}

ServerHandshake::Pending* ServerHandshake::admit(
		const NetEndpoint& from, const Nonce& nonce, double nowSeconds) {
	const auto existing = m_pending.find(from);
	if (existing != m_pending.end()) {
		if (existing->second.nonce == nonce) return &existing->second;
		m_pending.erase(existing);	// the same address began a new attempt
	}
	expire(nowSeconds);
	if (m_pending.size() >= m_limits.maxPending) return nullptr;
	const auto sameAddress = std::count_if(m_pending.begin(), m_pending.end(),
			[&](const auto& entry) { return entry.first.address == from.address; });
	if (static_cast<size_t>(sameAddress) >= m_limits.maxPendingPerAddress) return nullptr;
	Pending& pending = m_pending[from];
	pending.nonce = nonce;
	pending.started = nowSeconds;
	return &pending;
}

std::optional<SessionKeys> ServerHandshake::handle(const NetEndpoint& from, const uint8_t* data,
		size_t size, double nowSeconds, const SendFunction& send) {
	if (data == nullptr) return std::nullopt;
	ByteReader reader(data, size);
	uint8_t kind = 0;
	Nonce nonce{};
	if (!reader.u8(kind)) return std::nullopt;

	if (kind == static_cast<uint8_t>(Kind::Hello)) {
		uint32_t version = 0;
		if (size < kHelloBytes || !reader.u32(version) ||
				!reader.bytes(nonce.data(), nonce.size())) {
			return std::nullopt;
		}
		if (version != kHandshakeVersion) {
			ByteWriter writer = beginPacket(Kind::VersionMismatch);
			writer.bytes(nonce.data(), nonce.size());
			writer.u32(kHandshakeVersion);
			sendPacket(send, writer);
			return std::nullopt;
		}
		const uint64_t issuedMs = toMilliseconds(nowSeconds);
		const std::array<uint8_t, 32> mac = cookieMac(from, nonce, issuedMs);
		ByteWriter writer = beginPacket(Kind::Cookie);
		writer.bytes(nonce.data(), nonce.size());
		writeU64(writer, issuedMs);
		writer.bytes(mac.data(), mac.size());
		sendPacket(send, writer);
		return std::nullopt;
	}

	Cookie cookie;
	if (kind != static_cast<uint8_t>(Kind::KeyRequest) ||
			!reader.bytes(nonce.data(), nonce.size()) || !readU64(reader, cookie.issuedMs) ||
			!reader.bytes(cookie.mac.data(), cookie.mac.size()) ||
			!cookieValid(from, nonce, cookie, nowSeconds)) {
		return std::nullopt;
	}
	Pending* pending = admit(from, nonce, nowSeconds);
	if (pending == nullptr) return std::nullopt;

	std::optional<SessionKeys> established;
	if (pending->answered) {
		// Repeat the cached reply once per retransmitted pair of fragments.
		uint8_t index = 0;
		if (!reader.u8(index) || index != kFragmentCount - 1) return std::nullopt;
	} else {
		if (!readFragment(reader, pending->assembly) || !pending->assembly.complete() ||
				!spendExchange(nowSeconds)) {
			return std::nullopt;
		}
		std::array<uint8_t, kReplyBytes> reply{};
		SecretBytes<32> shared;
		if (crypto_kem_xwing_enc(reply.data(), shared.data(), pending->assembly.bytes.data()) !=
				0) {
			m_pending.erase(from);	// not a valid public key
			return std::nullopt;
		}
		const ServerPublicKey& identity = m_identity.publicKey();
		const Digest transcript =
				transcriptOf(nonce, pending->assembly.bytes.data(), reply.data(), identity);
		const std::array<uint8_t, 64> message = signedMessage(transcript);
		const ServerSignature signature = m_identity.sign(message.data(), message.size());
		std::memcpy(reply.data() + kCiphertextBytes, identity.data(), identity.size());
		std::memcpy(reply.data() + kCiphertextBytes + identity.size(), signature.data(),
				signature.size());
		pending->assembly.bytes = reply;
		pending->answered = true;
		established = deriveKeys(shared, transcript, true);
	}

	for (size_t index = 0; index < kFragmentCount; index++) {
		ByteWriter writer = beginPacket(Kind::KeyReply);
		writer.bytes(nonce.data(), nonce.size());
		writer.u8(static_cast<uint8_t>(index));
		writer.bytes(pending->assembly.bytes.data() + index * kFragmentBytes, kFragmentBytes);
		sendPacket(send, writer);
	}
	return established;
}

}  // namespace bird
