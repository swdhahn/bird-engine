#include "SealedFile.h"

#include <algorithm>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <utility>

#include "../NetErrors.h"
#include "CryptoText.h"
#include "Sodium.h"

namespace bird {
namespace {

constexpr char kMagic[8] = {'B', 'I', 'R', 'D', 'S', 'E', 'A', '1'};
constexpr size_t kLengthBytes = 4;
constexpr size_t kTagBytes = crypto_aead_xchacha20poly1305_ietf_ABYTES;

std::string keyPath(const std::string& path) {
	return path + ".key";
}

PrivateFile createFiles(const std::string& path, const SecretBytes<32>& key) {
	std::optional<PrivateFile> keyFile =
			PrivateFile::create(keyPath(path), PrivateAccess::CurrentUser);
	if (!keyFile) throw NetCryptoError("SealedFile: " + keyPath(path) + " already exists");
	try {
		std::string text = toHex(key.data(), key.size());
		keyFile->write(text.data(), text.size());
		wipeMemory(text.data(), text.size());
		std::optional<PrivateFile> file = PrivateFile::create(path, PrivateAccess::CurrentUser);
		if (!file) throw NetCryptoError("SealedFile: " + path + " already exists");
		file->write(kMagic, sizeof(kMagic));
		return std::move(*file);
	} catch (...) {
		keyFile->discard();
		throw;
	}
}

SecretBytes<32> randomKey() {
	SecretBytes<32> key;
	randomBytes(key.data(), key.size());
	return key;
}

}  // namespace

SealedFileWriter::SealedFileWriter(const std::string& path, uint64_t maxBytes)
	: m_key(randomKey()),
	  m_file(createFiles(path, m_key)),
	  m_remaining(maxBytes - std::min<uint64_t>(maxBytes, sizeof(kMagic))) {}

bool SealedFileWriter::write(const uint8_t* data, size_t size) {
	if (data == nullptr || size == 0 || size > kMaxSealedBlock) {
		throw std::invalid_argument("SealedFile: a block is empty or too large");
	}
	const size_t total = kLengthBytes + size + kTagBytes;
	if (total > m_remaining) return false;
	m_scratch.resize(total);
	for (size_t byte = 0; byte < kLengthBytes; byte++) {
		m_scratch[byte] = static_cast<uint8_t>(size >> (8 * byte));
	}
	crypto_aead_xchacha20poly1305_ietf_encrypt(m_scratch.data() + kLengthBytes, nullptr, data, size,
			m_scratch.data(), kLengthBytes, nullptr, nonceFor(m_blocks).data(), m_key.data());
	// In one piece, so that a crash cannot separate a length from its block.
	m_file.write(m_scratch.data(), total);
	m_remaining -= total;
	m_blocks++;
	return true;
}

SealedFileReader::SealedFileReader(const std::string& path) : m_file(path, std::ios::binary) {
	ensureSodium();
	if (!m_file) throw NetCryptoError("SealedFile: cannot read " + path);
	char magic[sizeof(kMagic)] = {};
	if (!m_file.read(magic, sizeof(magic)) || std::memcmp(magic, kMagic, sizeof(magic)) != 0) {
		throw NetCryptoError("SealedFile: " + path + " is not a sealed file");
	}
	std::ifstream keyFile(keyPath(path));
	std::string text;
	const bool valid = (keyFile >> text) && fromHex(text, m_key.data(), m_key.size());
	wipeMemory(text.data(), text.size());
	if (!valid) throw NetCryptoError("SealedFile: missing or malformed key " + keyPath(path));
}

bool SealedFileReader::read(std::vector<uint8_t>& out) {
	uint8_t length[kLengthBytes];
	if (!m_file.read(reinterpret_cast<char*>(length), sizeof(length))) return false;
	size_t size = 0;
	for (size_t byte = 0; byte < kLengthBytes; byte++) size |= size_t(length[byte]) << (8 * byte);
	if (size == 0 || size > kMaxSealedBlock) {
		throw NetCryptoError("SealedFile: the file was altered");
	}
	std::vector<uint8_t> sealed(size + kTagBytes);
	if (!m_file.read(reinterpret_cast<char*>(sealed.data()),
				static_cast<std::streamsize>(sealed.size()))) {
		return false;
	}
	out.resize(size);
	if (crypto_aead_xchacha20poly1305_ietf_decrypt(out.data(), nullptr, nullptr, sealed.data(),
				sealed.size(), length, kLengthBytes, nonceFor(m_blocks).data(),
				m_key.data()) != 0) {
		throw NetCryptoError("SealedFile: the file was altered, or the key does not match");
	}
	m_blocks++;
	return true;
}

}  // namespace bird
