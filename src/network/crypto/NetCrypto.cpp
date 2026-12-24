#include "NetCrypto.h"

#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

#include "../NetErrors.h"
#include "Sodium.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// After windows.h, which it requires.
#include <sddl.h>
#else
#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace bird {
namespace {

static_assert(crypto_sign_PUBLICKEYBYTES == 32 && crypto_sign_SECRETKEYBYTES == 64 &&
					  crypto_sign_SEEDBYTES == 32 && crypto_sign_BYTES == 64,
		"Ed25519 sizes");
static_assert(crypto_aead_xchacha20poly1305_ietf_KEYBYTES == 32 &&
					  crypto_aead_xchacha20poly1305_ietf_ABYTES == 16,
		"XChaCha20-Poly1305 sizes");

using Nonce = std::array<uint8_t, crypto_aead_xchacha20poly1305_ietf_NPUBBYTES>;

Nonce nonceFor(uint64_t counter) {
	Nonce nonce{};
	for (size_t byte = 0; byte < 8; byte++) {
		nonce[nonce.size() - 8 + byte] = static_cast<uint8_t>(counter >> (8 * byte));
	}
	return nonce;
}

std::string toHex(const uint8_t* data, size_t size) {
	std::string text(size * 2 + 1, '\0');
	sodium_bin2hex(text.data(), text.size(), data, size);
	text.pop_back();
	return text;
}

bool fromHex(const std::string& text, uint8_t* out, size_t size) {
	size_t written = 0;
	return text.size() == size * 2 &&
		   sodium_hex2bin(out, size, text.data(), text.size(), nullptr, &written, nullptr) == 0 &&
		   written == size;
}

/**
 * Creates `path` exclusively and writes `text`.
 * @return False when the file already exists.
 */
bool createPrivateFile(const std::string& path, const std::string& text) {
#if defined(_WIN32)
	// Grants access to the owner, administrators, and the system, and
	// inherits nothing from the folder.
	PSECURITY_DESCRIPTOR descriptor = nullptr;
	if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(
				"D:P(A;;FA;;;OW)(A;;FA;;;BA)(A;;FA;;;SY)", SDDL_REVISION_1, &descriptor, nullptr)) {
		throw NetCryptoError("ServerIdentity: cannot protect " + path);
	}
	SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
	const HANDLE file = CreateFileA(path.c_str(), GENERIC_WRITE, 0, &attributes, CREATE_NEW,
			FILE_ATTRIBUTE_NORMAL, nullptr);
	const DWORD error = GetLastError();
	LocalFree(descriptor);
	if (file == INVALID_HANDLE_VALUE) {
		if (error == ERROR_FILE_EXISTS) return false;
		throw NetCryptoError("ServerIdentity: cannot create " + path);
	}
	DWORD written = 0;
	const bool stored =
			WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) &&
			written == text.size();
	if (!CloseHandle(file) || !stored) {
		DeleteFileA(path.c_str());
		throw NetCryptoError("ServerIdentity: cannot write " + path);
	}
	return true;
#else
	const int file = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (file < 0) {
		if (errno == EEXIST) return false;
		throw NetCryptoError("ServerIdentity: cannot create " + path);
	}
	const ssize_t written = ::write(file, text.data(), text.size());
	const bool closed = ::close(file) == 0;
	if (written != static_cast<ssize_t>(text.size()) || !closed) {
		::unlink(path.c_str());
		throw NetCryptoError("ServerIdentity: cannot write " + path);
	}
	return true;
#endif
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

ServerIdentity ServerIdentity::loadOrCreate(const std::string& path) {
	SecretBytes<32> seed;
	randomBytes(seed.data(), seed.size());
	std::string text = toHex(seed.data(), seed.size());
	const bool created = createPrivateFile(path, text);
	if (!created) {
		std::ifstream input(path);
		text.clear();
		if (!(input >> text) || !fromHex(text, seed.data(), seed.size())) {
			wipeMemory(text.data(), text.size());
			throw NetCryptoError("ServerIdentity: malformed identity file " + path);
		}
	}
	wipeMemory(text.data(), text.size());
	return ServerIdentity(seed);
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
