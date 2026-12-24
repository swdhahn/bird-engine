#ifndef BIRD_NETWORK_IDENTITY_IDENTITYPROVIDER_H
#define BIRD_NETWORK_IDENTITY_IDENTITYPROVIDER_H

#include <cstdint>
#include <future>
#include <string>
#include <vector>

#include "../crypto/NetCrypto.h"

namespace bird {

/** What a proof of identity must be bound to. Equal on both ends of one connection. */
struct IdentityRequest {
	/**
	 * Secret value of this connection alone, derived from its handshake. A proof
	 * that covers this value is worthless on any other connection, so a server
	 * cannot pass on what a player sent to it.
	 */
	SecretBytes<32> challenge;
	/** The server that asks. */
	ServerPublicKey server{};
};

/**
 * Establishes who a player is, such as through a key on the device or an
 * account elsewhere.
 *
 * Both halves live in one class, because they must agree; a provider that
 * serves only one side throws from the other. Each half answers through a
 * future, which any thread may complete. An exception in that future refuses
 * the player. The session calls both functions on the main thread, so neither
 * may block.
 *
 * A provider that forwards a token from an external service must have the
 * service bind that token to the challenge, or at least to the server.
 * Otherwise a malicious server could use the token elsewhere in the player's
 * name.
 */
class IdentityProvider {
   public:
	/** Largest proof, in bytes. */
	static constexpr size_t kMaxProofBytes = 12 * 1024;
	/** Longest player id, in bytes. */
	static constexpr size_t kMaxIdBytes = 128;

	virtual ~IdentityProvider() = default;

	/** Name under which servers accept this provider: 1 to 32 printable characters. */
	virtual std::string name() const = 0;

	/** Client half: proves the local player's identity. */
	virtual std::future<std::vector<uint8_t>> prove(const IdentityRequest& request) = 0;

	/**
	 * Host half: verifies a proof, which may contain anything whatsoever.
	 * @return An id that is always the same for one player, and never for two.
	 */
	virtual std::future<std::string> verify(
			const IdentityRequest& request, std::vector<uint8_t> proof) = 0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_IDENTITY_IDENTITYPROVIDER_H
