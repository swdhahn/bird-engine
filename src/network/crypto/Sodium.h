#ifndef BIRD_NETWORK_CRYPTO_SODIUM_H
#define BIRD_NETWORK_CRYPTO_SODIUM_H

// Private to src/network/crypto/*.cpp. Engine headers never expose libsodium.
#include <sodium.h>

namespace bird {

/** Initialises libsodium once. @throws NetCryptoError when no entropy source exists. */
void ensureSodium();

}  // namespace bird

#endif	// BIRD_NETWORK_CRYPTO_SODIUM_H
