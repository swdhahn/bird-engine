#ifndef BIRD_NETWORK_SERVERSETTINGS_H
#define BIRD_NETWORK_SERVERSETTINGS_H

#include <cstdint>
#include <string>

namespace bird {

/**
 * Dedicated-server and listen-host configuration.
 *
 * `server/server.json` stores the same fields. A missing key keeps the
 * default. A key of the wrong JSON type, a port outside 1..65535, or a
 * non-positive tick rate is rejected. Port 0 is legal on a struct used by
 * tests (ephemeral bind) and illegal inside a loaded settings file.
 */
struct ServerSettings {
	std::string name = "Bird Server";
	std::string bindAddress = "0.0.0.0";
	uint16_t port = 7777;
	uint16_t maxPlayers = 16;
	float tickRate = 30.0f;
	std::string scene;
	std::string password;
	float timeoutSeconds = 10.0f;
	float interpolationDelay = 0.1f;

	/** Parses a settings document. @throws std::invalid_argument on a bad field. */
	static ServerSettings fromJson(const std::string& text);

	/** Writes a pretty JSON document. */
	std::string toJson() const;

	/**
	 * Reads a settings file.
	 * @throws std::runtime_error when the file cannot be read.
	 * @throws std::invalid_argument when the document is invalid.
	 */
	static ServerSettings loadFile(const std::string& path);

	/** Writes this document. @throws std::runtime_error when the file cannot be written. */
	void saveFile(const std::string& path) const;
};

}  // namespace bird

#endif	// BIRD_NETWORK_SERVERSETTINGS_H
