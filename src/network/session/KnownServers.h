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
 * the list in memory only.
 */
class KnownServers {
   public:
	/** @throws NetCryptoError when an existing file is malformed. */
	explicit KnownServers(std::string path = "");

	std::optional<ServerPublicKey> find(const std::string& address) const;

	/**
	 * Remembers a key and saves the file.
	 * @throws NetCryptoError when the file cannot be written.
	 */
	void remember(const std::string& address, const ServerPublicKey& key);

   private:
	std::string m_path;
	std::map<std::string, ServerPublicKey> m_keys;
};

}  // namespace bird

#endif	// BIRD_NETWORK_SESSION_KNOWNSERVERS_H
