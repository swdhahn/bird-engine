#ifndef BIRD_NETWORK_CRYPTO_NETCRYPTO_H
#define BIRD_NETWORK_CRYPTO_NETCRYPTO_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "PrivateFile.h"
#include "ReplayWindow.h"

namespace bird {

/** Overwrites memory in a way the compiler may not remove. */
void wipeMemory(void* data, size_t size);

/** Fixed-size secret, wiped on destruction. */
template <size_t Size>
class SecretBytes {
   public:
	SecretBytes() = default;
	SecretBytes(const SecretBytes&) = default;
	SecretBytes& operator=(const SecretBytes&) = default;
	~SecretBytes() {
		wipeMemory(m_bytes.data(), Size);
	}

	uint8_t* data() {
		return m_bytes.data();
	}
	const uint8_t* data() const {
		return m_bytes.data();
	}
	static constexpr size_t size() {
		return Size;
	}

   private:
	std::array<uint8_t, Size> m_bytes{};
};

/** Fills `data` from the operating system's cryptographic generator. */
void randomBytes(void* data, size_t size);

/**
 * Loads the secret stored at `path`, creating a random one on first use.
 * @throws NetCryptoError when the file is malformed or cannot be accessed.
 */
SecretBytes<32> loadOrCreateSecret(const std::string& path, PrivateAccess access);

/** Ed25519 public key that identifies a server. */
using ServerPublicKey = std::array<uint8_t, 32>;
using ServerSignature = std::array<uint8_t, 64>;

/** Lowercase hexadecimal form of a server key, as shown to players. */
std::string toFingerprint(const ServerPublicKey& key);

/** @throws std::invalid_argument when `text` is not 64 hexadecimal digits. */
ServerPublicKey parseFingerprint(const std::string& text);

/** Long-term key pair of a server, or of a player toward one server. */
class ServerIdentity {
   public:
	/** Creates a random identity. */
	static ServerIdentity generate();
	/** The identity that follows from a secret. */
	static ServerIdentity fromSeed(const SecretBytes<32>& seed);

	/**
	 * Loads the identity stored at `path`, creating the file on first use. New
	 * files are accessible to the owner only; on Windows, also to administrators.
	 * @throws NetCryptoError when the file is malformed or cannot be accessed.
	 */
	static ServerIdentity loadOrCreate(const std::string& path);

	const ServerPublicKey& publicKey() const {
		return m_publicKey;
	}
	ServerSignature sign(const uint8_t* message, size_t size) const;

   private:
	explicit ServerIdentity(const SecretBytes<32>& seed);

	ServerPublicKey m_publicKey{};
	SecretBytes<64> m_secretKey;
};

/** Verifies an Ed25519 signature. */
bool verifySignature(const ServerPublicKey& key, const uint8_t* message, size_t size,
		const ServerSignature& signature);

/**
 * Hashes a password with Argon2id for storage. Takes tens of milliseconds and
 * 64 MiB; keep off the simulation thread.
 * @throws NetCryptoError when memory is exhausted.
 */
std::string hashPassword(const std::string& password);

/** Checks a password against hashPassword() output, at the same cost. */
bool verifyPassword(const std::string& hash, const std::string& password);

/** One key per direction, from the local point of view. */
struct SessionKeys {
	SecretBytes<32> send;
	SecretBytes<32> receive;
	/** Equal on both ends and on no other connection; see IdentityRequest. */
	SecretBytes<32> identityChallenge;
};

/**
 * Authenticated encryption of the datagrams of one session.
 *
 * Wire layout: kind byte, low 16 bits of the packet counter, then the
 * XChaCha20-Poly1305 ciphertext and tag. The counter forms the nonce, which is
 * safe because every session derives fresh keys for each direction.
 */
class SecureChannel {
   public:
	static constexpr uint8_t kPacketKind = 5;
	static constexpr size_t kHeaderBytes = 3;
	static constexpr size_t kOverhead = kHeaderBytes + 16;

	explicit SecureChannel(const SessionKeys& keys) : m_keys(keys) {}

	/**
	 * Encrypts one payload.
	 * @param out Destination of at least `size + kOverhead` bytes; must not
	 *            overlap `payload`.
	 * @param counter Receives the packet counter.
	 * @return Bytes written.
	 * @throws std::invalid_argument when `capacity` is too small.
	 */
	size_t seal(
			const uint8_t* payload, size_t size, uint8_t* out, size_t capacity, uint64_t& counter);

	/**
	 * Authenticates and decrypts one datagram.
	 * @return False for a forged, replayed, stale, or malformed datagram, and
	 *         when `capacity` is too small. The channel is then unchanged.
	 */
	bool open(const uint8_t* packet, size_t packetSize, uint8_t* out, size_t capacity, size_t& size,
			uint64_t& counter);

   private:
	SessionKeys m_keys;
	uint64_t m_sent = 0;
	ReplayWindow m_window;
};

}  // namespace bird

#endif	// BIRD_NETWORK_CRYPTO_NETCRYPTO_H
