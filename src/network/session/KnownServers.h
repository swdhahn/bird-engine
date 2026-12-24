#ifndef BIRD_NETWORK_SESSION_KNOWNSERVERS_H
#define BIRD_NETWORK_SESSION_KNOWNSERVERS_H

#include <map>
#include <optional>
#include <string>

#include "../crypto/NetCrypto.h"

namespace bird {

/**
 * Server keys remembered from earlier visits, as SSH remembers hosts.
 *
 * The file holds one "address fingerprint" pair per line. An empty path keeps
 * the list in memory only. Several copies of a game may share one file.
 */
class KnownServers {
   public:
	/** @throws NetCryptoError when an existing file is malformed. */
	explicit KnownServers(std::string path = "");

	std::optional<ServerPublicKey> find(const std::string& address) const;

	/**
	 * Remembers a key and saves the file.
	 * @throws NetCryptoError when the file cannot be read or written, or when
	 *         another program has meanwhile saved a different key for the address.
	 */
	void remember(const std::string& address, const ServerPublicKey& key);

   private:
	using Keys = std::map<std::string, ServerPublicKey>;
	Keys load() const;

	std::string m_path;
	Keys m_keys;
};

}  // namespace bird

#endif	// BIRD_NETWORK_SESSION_KNOWNSERVERS_H
