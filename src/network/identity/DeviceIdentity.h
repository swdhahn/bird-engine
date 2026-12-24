#ifndef BIRD_NETWORK_IDENTITY_DEVICEIDENTITY_H
#define BIRD_NETWORK_IDENTITY_DEVICEIDENTITY_H

#include <optional>
#include <string>

#include "IdentityProvider.h"

namespace bird {

/**
 * Recognizes a player by a key on their device; needs no account.
 *
 * The device keeps one random secret. From that secret and the public key of a
 * server follows a separate Ed25519 key for each server, so two servers cannot
 * tell that they know the same player. Servers that should recognize the same
 * players must share one identity file.
 *
 * Whoever deletes the secret is a new player everywhere.
 */
class DeviceIdentity final : public IdentityProvider {
   public:
	static constexpr const char* kName = "device";

	/** Uses a secret that ends with this object. */
	DeviceIdentity();
	/**
	 * Uses the secret stored at `path`, which is created on first use and which
	 * only the current user can open.
	 */
	explicit DeviceIdentity(std::string path);

	/**
	 * Place of the current user's key: `BirdEngine/device.key` within the local
	 * application data.
	 * @throws NetCryptoError when the user has no such folder.
	 */
	static std::string defaultPath();

	std::string name() const override;
	std::future<std::vector<uint8_t>> prove(const IdentityRequest& request) override;
	std::future<std::string> verify(
			const IdentityRequest& request, std::vector<uint8_t> proof) override;

	/**
	 * The id that verify() yields for this device on that server.
	 * @throws NetCryptoError when the secret cannot be read or created.
	 */
	std::string idFor(const ServerPublicKey& server);

   private:
	ServerIdentity keyFor(const ServerPublicKey& server);

	std::string m_path;
	std::optional<SecretBytes<32>> m_secret;
};

}  // namespace bird

#endif	// BIRD_NETWORK_IDENTITY_DEVICEIDENTITY_H
