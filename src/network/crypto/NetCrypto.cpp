#include "NetCrypto.h"

#include <cstring>
#include <fstream>
#include <limits>
#include <optional>
#include <stdexcept>

#include "../NetErrors.h"
#include "CryptoText.h"
#include "PrivateFile.h"
#include "Sodium.h"

namespace bird {
namespace {

static_assert(crypto_sign_PUBLICKEYBYTES == 32 && crypto_sign_SECRETKEYBYTES == 64 &&
					  crypto_sign_SEEDBYTES == 32 && crypto_sign_BYTES == 64,
		"Ed25519 sizes");
static_assert(crypto_aead_xchacha20poly1305_ietf_KEYBYTES == 32 &&
					  crypto_aead_xchacha20poly1305_ietf_ABYTES == 16,
		"XChaCha20-Poly1305 sizes");

/**
 * Creates `path` exclusively and writes `text`.
 * @return False when the file already exists.
 */
bool createPrivateFile(const std::string& path, const std::string& text, PrivateAccess access) {
	std::optional<PrivateFile> file = PrivateFile::create(path, access);
	if (!file) return false;
	try {
		file->write(text.data(), text.size());
	} catch (...) {
		file->discard();
		throw;
	}
	return true;
}

}  // namespace

void ensureSodium() {
	static const int status = sodium_init();
	if (status < 0) throw NetCryptoError("libsodium initialisation failed");
}

void wipeMemory(void* data, size_t size) {
	sodium_memzero(data, size);
}

void randomBytes(void* data, size_t size) {
	ensureSodium();
	randombytes_buf(data, size);
}

std::string toFingerprint(const ServerPublicKey& key) {
	return toHex(key.data(), key.size());
}

ServerPublicKey parseFingerprint(const std::string& text) {
	ServerPublicKey key{};
	if (!fromHex(text, key.data(), key.size())) {
		throw std::invalid_argument("parseFingerprint: expected 64 hexadecimal digits");
	}
	return key;
}

ServerIdentity::ServerIdentity(const SecretBytes<32>& seed) {
	ensureSodium();
	crypto_sign_seed_keypair(m_publicKey.data(), m_secretKey.data(), seed.data());
}

ServerIdentity ServerIdentity::generate() {
	SecretBytes<32> seed;
	randomBytes(seed.data(), seed.size());
	return ServerIdentity(seed);
}

ServerIdentity ServerIdentity::fromSeed(const SecretBytes<32>& seed) {
	return ServerIdentity(seed);
}

ServerIdentity ServerIdentity::loadOrCreate(const std::string& path) {
	return ServerIdentity(loadOrCreateSecret(path, PrivateAccess::OwnerAndAdministrators));
}

SecretBytes<32> loadOrCreateSecret(const std::string& path, PrivateAccess access) {
	SecretBytes<32> seed;
	randomBytes(seed.data(), seed.size());
	std::string text = toHex(seed.data(), seed.size());
	const bool created = createPrivateFile(path, text, access);
	if (!created) {
		std::ifstream input(path);
		text.clear();
		if (!(input >> text) || !fromHex(text, seed.data(), seed.size())) {
			wipeMemory(text.data(), text.size());
			throw NetCryptoError("loadOrCreateSecret: malformed key file " + path);
		}
	}
	wipeMemory(text.data(), text.size());
	return seed;
}

ServerSignature ServerIdentity::sign(const uint8_t* message, size_t size) const {
	ServerSignature signature{};
	crypto_sign_detached(signature.data(), nullptr, message, size, m_secretKey.data());
	return signature;
}

bool verifySignature(const ServerPublicKey& key, const uint8_t* message, size_t size,
		const ServerSignature& signature) {
	ensureSodium();
	return crypto_sign_verify_detached(signature.data(), message, size, key.data()) == 0;
}

std::string hashPassword(const std::string& password) {
	ensureSodium();
	char hash[crypto_pwhash_STRBYTES] = {};
	if (crypto_pwhash_str_alg(hash, password.data(), password.size(),
				crypto_pwhash_OPSLIMIT_INTERACTIVE, crypto_pwhash_MEMLIMIT_INTERACTIVE,
				crypto_pwhash_ALG_ARGON2ID13) != 0) {
		throw NetCryptoError("hashPassword: out of memory");
	}
	return hash;
}

bool verifyPassword(const std::string& hash, const std::string& password) {
	ensureSodium();
	return crypto_pwhash_str_verify(hash.c_str(), password.data(), password.size()) == 0;
}

size_t SecureChannel::seal(
		const uint8_t* payload, size_t size, uint8_t* out, size_t capacity, uint64_t& counter) {
	if (capacity < kOverhead || size > capacity - kOverhead) {
		throw std::invalid_argument("SecureChannel: output buffer too small");
	}
	if (m_sent == std::numeric_limits<uint64_t>::max()) {
		throw NetCryptoError("SecureChannel: packet counter exhausted");
	}
	counter = ++m_sent;
	out[0] = kPacketKind;
	out[1] = static_cast<uint8_t>(counter);
	out[2] = static_cast<uint8_t>(counter >> 8);
	const Nonce nonce = nonceFor(counter);
	unsigned long long written = 0;
	crypto_aead_xchacha20poly1305_ietf_encrypt(out + kHeaderBytes, &written, payload, size, out,
			kHeaderBytes, nullptr, nonce.data(), m_keys.send.data());
	return kHeaderBytes + static_cast<size_t>(written);
}

bool SecureChannel::open(const uint8_t* packet, size_t packetSize, uint8_t* out, size_t capacity,
		size_t& size, uint64_t& counter) {
	if (packet == nullptr || packetSize < kOverhead || packet[0] != kPacketKind ||
			packetSize - kOverhead > capacity) {
		return false;
	}
	const uint64_t candidate = m_window.expand(static_cast<uint16_t>(packet[1] | (packet[2] << 8)));
	if (!m_window.accepts(candidate)) return false;
	const Nonce nonce = nonceFor(candidate);
	unsigned long long written = 0;
	if (crypto_aead_xchacha20poly1305_ietf_decrypt(out, &written, nullptr, packet + kHeaderBytes,
				packetSize - kHeaderBytes, packet, kHeaderBytes, nonce.data(),
				m_keys.receive.data()) != 0) {
		return false;
	}
	m_window.commit(candidate);
	size = static_cast<size_t>(written);
	counter = candidate;
	return true;
}

}  // namespace bird
