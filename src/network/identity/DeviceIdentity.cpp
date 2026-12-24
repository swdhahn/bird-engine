#include "DeviceIdentity.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <utility>

#include "../NetErrors.h"
#include "../crypto/Sodium.h"

namespace bird {
namespace {

constexpr size_t kLabelBytes = 32;
constexpr char kKeyLabel[kLabelBytes + 1] = "bird-engine device identity v1..";
constexpr char kProofLabel[kLabelBytes + 1] = "bird-engine player identity v1..";
/** Public key, then signature. */
constexpr size_t kProofBytes = 32 + 64;

/** The label keeps a signature from having any meaning in another protocol. */
std::array<uint8_t, 64> signedMessage(const IdentityRequest& request) {
	std::array<uint8_t, 64> message{};
	std::memcpy(message.data(), kProofLabel, kLabelBytes);
	std::memcpy(message.data() + kLabelBytes, request.challenge.data(), 32);
	return message;
}

template <typename T, typename Work>
std::future<T> answer(Work work) {
	std::promise<T> promise;
	try {
		promise.set_value(work());
	} catch (...) {
		promise.set_exception(std::current_exception());
	}
	return promise.get_future();
}

std::string environment(const char* name) {
	const char* value = std::getenv(name);
	return value == nullptr ? std::string() : std::string(value);
}

}  // namespace

DeviceIdentity::DeviceIdentity() : m_secret(SecretBytes<32>()) {
	randomBytes(m_secret->data(), m_secret->size());
}

DeviceIdentity::DeviceIdentity(std::string path) : m_path(std::move(path)) {}

std::string DeviceIdentity::defaultPath() {
	namespace fs = std::filesystem;
	fs::path folder;
#if defined(_WIN32)
	folder = environment("LOCALAPPDATA");
#elif defined(__APPLE__)
	if (const std::string home = environment("HOME"); !home.empty()) {
		folder = fs::path(home) / "Library" / "Application Support";
	}
#else
	folder = environment("XDG_DATA_HOME");
	if (const std::string home = environment("HOME"); folder.empty() && !home.empty()) {
		folder = fs::path(home) / ".local" / "share";
	}
#endif
	if (!folder.is_absolute()) throw NetCryptoError("DeviceIdentity: the user has no data folder");
	return (folder / "BirdEngine" / "device.key").string();
}

std::string DeviceIdentity::name() const {
	return kName;
}

ServerIdentity DeviceIdentity::keyFor(const ServerPublicKey& server) {
	if (!m_secret) {
		std::error_code ignored;  // opening the file reports the failure
		std::filesystem::create_directories(std::filesystem::path(m_path).parent_path(), ignored);
		m_secret = loadOrCreateSecret(m_path, PrivateAccess::CurrentUser);
	}
	SecretBytes<32> seed;
	std::array<uint8_t, kLabelBytes + 32> input{};
	std::memcpy(input.data(), kKeyLabel, kLabelBytes);
	std::memcpy(input.data() + kLabelBytes, server.data(), server.size());
	crypto_generichash(seed.data(), seed.size(), input.data(), input.size(), m_secret->data(),
			m_secret->size());
	return ServerIdentity::fromSeed(seed);
}

std::string DeviceIdentity::idFor(const ServerPublicKey& server) {
	return toFingerprint(keyFor(server).publicKey());
}

std::future<std::vector<uint8_t>> DeviceIdentity::prove(const IdentityRequest& request) {
	return answer<std::vector<uint8_t>>([&] {
		const ServerIdentity key = keyFor(request.server);
		std::array<uint8_t, 64> message = signedMessage(request);
		const ServerSignature signature = key.sign(message.data(), message.size());
		wipeMemory(message.data(), message.size());
		std::vector<uint8_t> proof(key.publicKey().begin(), key.publicKey().end());
		proof.insert(proof.end(), signature.begin(), signature.end());
		return proof;
	});
}

std::future<std::string> DeviceIdentity::verify(
		const IdentityRequest& request, std::vector<uint8_t> proof) {
	// One Ed25519 verification; handshakes already limit how many arrive.
	return answer<std::string>([&] {
		if (proof.size() != kProofBytes) throw NetCryptoError("DeviceIdentity: malformed proof");
		ServerPublicKey key{};
		ServerSignature signature{};
		std::memcpy(key.data(), proof.data(), key.size());
		std::memcpy(signature.data(), proof.data() + key.size(), signature.size());
		std::array<uint8_t, 64> message = signedMessage(request);
		const bool valid = verifySignature(key, message.data(), message.size(), signature);
		wipeMemory(message.data(), message.size());
		if (!valid) throw NetCryptoError("DeviceIdentity: wrong signature");
		return toFingerprint(key);
	});
}

}  // namespace bird
