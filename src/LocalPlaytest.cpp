#include "LocalPlaytest.h"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace bird {
namespace {

constexpr const char* kLoopback = "127.0.0.1";
constexpr int kWindowOffset = 48;

/** Where a program on this computer reaches the session. */
std::string addressOf(NetEndpoint endpoint) {
	const auto first = endpoint.address.begin();
	const bool everyIPv6 =
			std::all_of(first, endpoint.address.end(), [](uint8_t part) { return part == 0; });
	const bool everyIPv4 = endpoint.isIPv4() && std::all_of(first + 12, endpoint.address.end(),
														[](uint8_t part) { return part == 0; });
	if (everyIPv6 || everyIPv4) return std::string(kLoopback) + ":" + std::to_string(endpoint.port);
	return endpoint.toString();
}

}  // namespace

LocalPlaytest::LocalPlaytest(NetSession& session, const ApplicationConfig& config, int players)
	: m_session(session) {
	if (players < 1 || players > kMaxPlayers) {
		throw std::invalid_argument("LocalPlaytest: the number of players must lie within 1..8");
	}
	if (config.application.empty()) {
		throw std::logic_error("LocalPlaytest: the application to start is unknown");
	}
	if (session.role() == NetRole::Client) {
		throw std::logic_error("LocalPlaytest: only a host can add test players");
	}
	if (session.role() == NetRole::Host && !session.settings().passwordHash.empty()) {
		throw std::logic_error("LocalPlaytest: the session requires a password");
	}
	const std::string program = platform::executablePath();
	if (session.role() == NetRole::Offline) {
		ServerSettings settings;
		settings.name = "Playtest";
		settings.bindAddress = kLoopback;
		settings.port = 0;
		session.host(settings);
		m_hosting = true;
	}
	try {
		for (int player = 1; player <= players; player++) {
			std::vector<std::string> arguments{config.resourceDirectory,
					"--connect", addressOf(session.localEndpoint()), "--name",
					"Tester " + std::to_string(player), "--fingerprint",
					session.serverFingerprint(), "--renderer",
					graphicsPipelineName(config.renderer),
					// With this device's own key, each copy would replace the one before.
					"--temporary-identity"};
			if (!config.isProgram) arguments.insert(arguments.begin(), config.application);
			if (!session.settings().gameId.empty()) {
				arguments.insert(arguments.end(), {"--game-id", session.settings().gameId});
			}
			m_players.emplace_back(program, arguments, player * kWindowOffset);
		}
	} catch (...) {
		if (m_hosting) session.close();
		throw;
	}
}

LocalPlaytest::~LocalPlaytest() {
	if (m_hosting && m_session.role() == NetRole::Host) m_session.close();
}

}  // namespace bird
