#ifndef BIRD_NETWORK_CRYPTO_CRYPTOTEXT_H
#define BIRD_NETWORK_CRYPTO_CRYPTOTEXT_H

// Private to src/network/crypto/*.cpp.
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "Sodium.h"

namespace bird {

using Nonce = std::array<uint8_t, crypto_aead_xchacha20poly1305_ietf_NPUBBYTES>;

/** Nonce of the packet or block with this number. Safe only under a key used for one series. */
inline Nonce nonceFor(uint64_t counter) {
	Nonce nonce{};
	for (size_t byte = 0; byte < 8; byte++) {
		nonce[nonce.size() - 8 + byte] = static_cast<uint8_t>(counter >> (8 * byte));
	}
	return nonce;
}

inline std::string toHex(const uint8_t* data, size_t size) {
	std::string text(size * 2 + 1, '\0');
	sodium_bin2hex(text.data(), text.size(), data, size);
	text.pop_back();
	return text;
}

inline bool fromHex(const std::string& text, uint8_t* out, size_t size) {
	size_t written = 0;
	return text.size() == size * 2 &&
		   sodium_hex2bin(out, size, text.data(), text.size(), nullptr, &written, nullptr) == 0 &&
		   written == size;
}

}  // namespace bird

#endif	// BIRD_NETWORK_CRYPTO_CRYPTOTEXT_H
