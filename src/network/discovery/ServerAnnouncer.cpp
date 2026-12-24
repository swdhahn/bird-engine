#include "ServerAnnouncer.h"

#include <algorithm>
#include <stdexcept>
#include <string>

#include "../../platform/Log.h"
#include "../NetErrors.h"
#include "../socket/HostAddress.h"
#include "../wire/NetBuffer.h"
#include "DirectoryProtocol.h"

namespace bird {
namespace {

using directory::Message;

constexpr double kFirstPauseSeconds = 5.0;
constexpr double kLongestPauseSeconds = 300.0;
constexpr double kJoiningInterval = 0.05;
/** An idle link needs little attention. */
constexpr double kIdleInterval = 1.0;

}  // namespace

ServerAnnouncer::ServerAnnouncer(const NetSession& server, NetSocket* socket)
	: m_server(server), m_socket(socket) {}

void ServerAnnouncer::update(double nowSeconds) {
	const ServerSettings& settings = m_server.settings();
	const bool hosting = m_server.role() == NetRole::Host && m_server.replaying() == nullptr;
	if (!hosting || !settings.publicListing || settings.directory.empty() ||
			m_epoch != m_server.epoch()) {
		m_link.reset();
		m_listed = false;
		m_warned = false;
		m_epoch = m_server.epoch();
		m_nextAttempt = nowSeconds;
		m_nextUpdate = nowSeconds;
		m_pause = kFirstPauseSeconds;
		if (!hosting || !settings.publicListing || settings.directory.empty()) return;
	}
	if (nowSeconds < m_nextUpdate) return;
	if (!m_link) {
		if (nowSeconds < m_nextAttempt) return;
		connect(nowSeconds);
		if (!m_link) return;
	}
	m_link->poll(nowSeconds);
	for (const NetSession::Event& event : m_link->takeEvents()) {
		if (event.kind == NetSession::Event::Kind::Connected) {
			announce();
		} else if (event.kind == NetSession::Event::Kind::Disconnected) {
			platform::log(platform::LogLevel::Warning,
					"Not listed at " + settings.directory + ": " + event.text);
			m_listed = false;
			m_link.reset();
			m_nextAttempt = nowSeconds + m_pause;
			m_pause = std::min(m_pause * 2.0, kLongestPauseSeconds);
			return;
		}
	}
	m_link->flush(nowSeconds);
	m_nextUpdate = nowSeconds + (m_listed ? kIdleInterval : kJoiningInterval);
}

void ServerAnnouncer::connect(double nowSeconds) {
	m_nextAttempt = nowSeconds + m_pause;
	try {
		const HostAddress address =
				HostAddress::parse(m_server.settings().directory, directory::kDefaultPort);
		auto link = m_socket == nullptr ? std::make_unique<NetSession>()
										: std::make_unique<NetSession>(*m_socket);
		link->setMessageHandler([this](uint32_t, NetChannel, const uint8_t* data, size_t size) {
			hear(data, size);
		});
		JoinSettings join;
		join.host = address.host;
		join.port = address.port;
		join.playerName = "server";
		join.gameId = directory::kGameId;
		// A server reveals to the service only what every player may know.
		join.identityProvider.clear();
		link->join(join);
		m_link = std::move(link);
	} catch (const std::exception& error) {
		platform::log(platform::LogLevel::Warning,
				"Not listed at " + m_server.settings().directory + ": " + error.what());
		m_pause = std::min(m_pause * 2.0, kLongestPauseSeconds);
	}
}

void ServerAnnouncer::announce() {
	const ServerPublicKey key = parseFingerprint(m_server.serverFingerprint());
	ByteWriter message;
	message.u8(static_cast<uint8_t>(Message::Announce));
	message.u16(m_server.localEndpoint().port);
	message.bytes(key.data(), key.size());
	message.str16(m_server.settings().gameId);
	m_link->send(kHostPeerId, NetChannel::Reliable, message.data().data(), message.data().size());
}

void ServerAnnouncer::hear(const uint8_t* data, size_t size) {
	if (size != 2 || data[0] != static_cast<uint8_t>(Message::Reachable)) return;
	const bool listed = data[1] == 1;
	if (listed) {
		m_pause = kFirstPauseSeconds;
		if (!m_listed) {
			platform::log(platform::LogLevel::Info, "Listed at " + m_server.settings().directory);
		}
		m_warned = false;
	} else if (!m_warned) {
		m_warned = true;
		platform::log(platform::LogLevel::Warning,
				"Not listed: players outside cannot reach UDP port " +
						std::to_string(m_server.localEndpoint().port) +
						". Open it in the firewall, and forward it in the router");
	}
	m_listed = listed;
}

}  // namespace bird
