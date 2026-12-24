#ifndef BIRD_NETWORK_SESSION_SERVERSETTINGS_H
#define BIRD_NETWORK_SESSION_SERVERSETTINGS_H

#include <cstdint>
#include <string>
#include <vector>

namespace bird {

/**
 * Dedicated-server and listen-host configuration.
 *
 * `server/server.json` stores the same fields. A missing key keeps the
 * default. A key of the wrong JSON type, a port outside 1..65535, or a
 * non-positive tick rate is rejected. A plain "password" key is accepted on
 * load and hashed at once; saving writes only the hash. Port 0 is legal on a struct used by
 * tests (ephemeral bind) and illegal inside a loaded settings file.
 */
struct ServerSettings {
	std::string name = "Bird Server";
	/** Numeric address. Empty accepts IPv4 and IPv6 on every interface. */
	std::string bindAddress;
	uint16_t port = 7777;
	uint16_t maxPlayers = 16;
	float tickRate = 30.0f;
	/** Level in which the session begins; see LevelSystem. */
	std::string scene;
	/** Argon2id hash; empty admits everyone. Set through setPassword(). */
	std::string passwordHash;
	/**
	 * Server key file, created on first use. Empty generates a throwaway key,
	 * so clients that pinned it refuse the next session. loadFile() never
	 * leaves this empty.
	 */
	std::string identityFile;
	/** Clients built for another game or version are refused. */
	std::string gameId;
	/** A dedicated server has no local player. */
	bool dedicated = false;
	float timeoutSeconds = 10.0f;
	float interpolationDelay = 0.1f;
	/**
	 * Metres within which a player receives an object; 0 is unlimited. Single
	 * objects differ through ReplicationSystem::setViewDistance().
	 */
	float viewDistance = 0.0f;
	/**
	 * Most seconds that ReplicationSystem::rewind() goes back. More is fairer
	 * to players on slow links, and less so to those they shoot at.
	 */
	float maxRewind = 0.3f;
	/** Most seconds a player may take to load a level. */
	float loadSeconds = 60.0f;

	/**
	 * Names of the identity providers whose players may join; see
	 * NetSession::registerIdentityProvider().
	 */
	std::vector<std::string> identityProviders{"device"};
	/** Whether players may join without any identity. */
	bool allowGuests = false;
	/** File of bans; empty keeps them for the session. loadFile() never leaves this empty. */
	std::string banFile;
	/**
	 * Admits nobody but the players of `whitelistFile`, whatever password they
	 * know; see NetSession::allow(). Guests, who prove nothing, stay outside.
	 */
	bool whitelist = false;
	/** File of admitted players; empty keeps them for the session, as with `banFile`. */
	std::string whitelistFile;
	/**
	 * Seconds for which a player whose link failed keeps their place, objects,
	 * and peer id; 0 ends all three at once. Guests are never recognized.
	 */
	float reconnectSeconds = 60.0f;

	/**
	 * Whether the server describes itself to anybody who asks, and so appears
	 * in searches of the local network. Silent otherwise.
	 */
	bool publicListing = false;
	/**
	 * Service that lists this server for players everywhere, as `host[:port]`;
	 * see ServerDirectory. Requires `publicListing`.
	 */
	std::string directory;
	/** Engine-internal, never stored: visitors learn nothing about one another. */
	bool hidesPlayers = false;

	/** Replaces the password. Empty removes the password. Takes tens of milliseconds. */
	void setPassword(const std::string& password);

	/**
	 * Parses a settings document.
	 * @param defaultPort Applies when the document names none.
	 * @throws std::invalid_argument on a bad field.
	 */
	static ServerSettings fromJson(const std::string& text, uint16_t defaultPort = 7777);

	/** Writes a pretty JSON document. */
	std::string toJson() const;

	/**
	 * Reads a settings file. Without an `identityFile`, the key is kept beside
	 * the settings: `server.json` uses `server.key`. Likewise, bans without a
	 * `banFile` go to `server.bans.json`, and admitted players without a
	 * `whitelistFile` to `server.whitelist.json`.
	 * @param defaultPort Applies when the document names none.
	 * @throws std::runtime_error when the file cannot be read.
	 * @throws std::invalid_argument when the document is invalid.
	 */
	static ServerSettings loadFile(const std::string& path, uint16_t defaultPort = 7777);

	/** Writes this document. @throws std::runtime_error when the file cannot be written. */
	void saveFile(const std::string& path) const;
};

}  // namespace bird

#endif	// BIRD_NETWORK_SESSION_SERVERSETTINGS_H
