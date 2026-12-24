#include "ServerBrowser.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

#include "../socket/HostAddress.h"
#include "../socket/UdpSocket.h"
#include "../wire/NetBuffer.h"
#include "DirectoryProtocol.h"
#include "LocalNetworks.h"

namespace bird {
namespace {

using directory::Message;

constexpr int kNearbyPorts = 8;
constexpr int kNearbyRounds = 3;
constexpr double kNearbyRoundSeconds = 0.4;
/** Longest wait for the list service. */
constexpr double kDirectorySeconds = 6.0;
constexpr double kAnswerSeconds = 0.5;
constexpr int kMaxAttempts = 3;
/** Questions per second, about one megabit. */
constexpr double kQuestionRate = 250.0;
constexpr int kMaxAnswersPerUpdate = 128;
/** Strangers on the local network may answer as often as they please. */
constexpr size_t kMaxNearbyServers = 200;

std::vector<NetEndpoint> nearbyEndpoints(const ServerSearch& search) {
	std::vector<NetEndpoint> endpoints;
	if (!search.nearby) return endpoints;
	const int last = std::min(65535, search.nearbyPort + kNearbyPorts - 1);
	for (int port = search.nearbyPort; port <= last; port++) {
		const auto found = localNetworks(static_cast<uint16_t>(port));
		endpoints.insert(endpoints.end(), found.begin(), found.end());
	}
	return endpoints;
}

std::unique_ptr<NetSocket> openBroadcastSocket() {
	auto socket = std::make_unique<UdpSocket>();
	socket->allowBroadcast();
	return socket;
}

}  // namespace

ServerBrowser::ServerBrowser(const ServerSearch& search)
	: m_search(search),
	  m_ownSocket(openBroadcastSocket()),
	  m_questions(*m_ownSocket),
	  m_nearby(nearbyEndpoints(search)),
	  m_directory(search.directory.empty() ? nullptr : std::make_unique<NetSession>()) {
	begin();
}

ServerBrowser::ServerBrowser(const ServerSearch& search, NetSocket& questions, NetSocket& directory,
		std::vector<NetEndpoint> nearby)
	: m_search(search),
	  m_questions(questions),
	  m_nearby(std::move(nearby)),
	  m_directory(search.directory.empty() ? nullptr : std::make_unique<NetSession>(directory)) {
	begin();
}

void ServerBrowser::begin() {
	if (m_search.gameId.size() > query::kMaxTextBytes || m_search.nearbyPort == 0 ||
			!(m_search.seconds > 0.0) || !std::isfinite(m_search.seconds)) {
		throw std::invalid_argument("ServerBrowser: invalid search");
	}
	if (!m_directory) return;
	const HostAddress address = HostAddress::parse(m_search.directory, directory::kDefaultPort);
	JoinSettings join;
	join.host = address.host;
	join.port = address.port;
	join.playerName = "browser";
	join.gameId = directory::kGameId;
	join.fingerprint = m_search.directoryKey;
	join.knownServersFile = m_search.knownServersFile;
	// Searching reveals no identity.
	join.identityProvider.clear();
	join.timeoutSeconds = static_cast<float>(kDirectorySeconds);
	m_directory->setMessageHandler([this](uint32_t, NetChannel, const uint8_t* data, size_t size) {
		hearDirectory(data, size);
	});
	m_directory->join(join);
}

void ServerBrowser::update(double nowSeconds) {
	if (m_finished) return;
	if (!m_started) {
		m_started = nowSeconds;
		m_deadline = nowSeconds + m_search.seconds;
	} else {
		m_allowance = std::min(m_allowance + (nowSeconds - m_now) * kQuestionRate, 32.0);
	}
	m_now = nowSeconds;
	receiveAnswers(nowSeconds);
	updateDirectory(nowSeconds);
	askNearby(nowSeconds);
	askTargets(nowSeconds);
	m_finished = nowSeconds >= m_deadline && !m_directory;
}

void ServerBrowser::ask(const NetEndpoint& to, const query::QuestionId& id) {
	const auto datagram = query::writeQuestion({id, m_search.gameId});
	m_questions.send(to, datagram.data(), datagram.size());
}

void ServerBrowser::askNearby(double nowSeconds) {
	if (m_nearby.empty() || m_nearbyRounds >= kNearbyRounds ||
			nowSeconds < *m_started + m_nearbyRounds * kNearbyRoundSeconds) {
		return;
	}
	m_nearbyRounds++;
	query::QuestionId id;
	randomBytes(id.data(), id.size());
	m_sent[id] = {nowSeconds, std::nullopt};
	for (const NetEndpoint& endpoint : m_nearby) ask(endpoint, id);
}

void ServerBrowser::askTargets(double nowSeconds) {
	while (!m_targets.empty() && m_targets.front().first <= nowSeconds && m_allowance >= 1.0) {
		Target target = m_targets.front().second;
		m_targets.pop_front();
		const bool answered =
				std::any_of(m_servers.begin(), m_servers.end(), [&](const ServerListing& server) {
					return server.endpoint == target.endpoint && server.key == target.key;
				});
		if (answered) continue;
		m_allowance -= 1.0;
		target.attempts++;
		query::QuestionId id;
		randomBytes(id.data(), id.size());
		m_sent[id] = {nowSeconds, target};
		ask(target.endpoint, id);
		if (target.attempts < kMaxAttempts) {
			m_targets.emplace_back(nowSeconds + kAnswerSeconds, target);
		}
	}
}

void ServerBrowser::receiveAnswers(double nowSeconds) {
	uint8_t buffer[kNetMaxDatagram];
	ServerListing listing;
	size_t size = 0;
	for (int count = 0; count < kMaxAnswersPerUpdate; count++) {
		if (!m_questions.receive(listing.endpoint, buffer, sizeof(buffer), size)) return;
		const auto id = query::readAnswerId(buffer, size);
		if (!id) continue;
		const auto sent = m_sent.find(*id);
		if (sent == m_sent.end()) continue;
		const std::optional<Target>& target = sent->second.target;
		if (target && target->endpoint != listing.endpoint) continue;
		const auto answer = query::readAnswer(buffer, size);
		if (!answer || answer->info.gameId != m_search.gameId ||
				(target && target->key != answer->key)) {
			continue;
		}
		listing.key = answer->key;
		listing.info = answer->info;
		listing.delaySeconds = nowSeconds - sent->second.seconds;
		listing.nearby = !target.has_value();
		store(listing);
	}
}

void ServerBrowser::store(ServerListing listing) {
	// One server may be reachable at several addresses; the nearest one counts.
	const auto known = std::find_if(m_servers.begin(), m_servers.end(), [&](const auto& other) {
		return other.key == listing.key && other.endpoint.port == listing.endpoint.port;
	});
	if (known != m_servers.end()) {
		if (known->nearby && !listing.nearby) return;
		if (known->nearby == listing.nearby && known->delaySeconds <= listing.delaySeconds) return;
		m_servers.erase(known);
	} else if (listing.nearby && m_servers.size() >= kMaxNearbyServers) {
		return;
	}
	const auto place = std::upper_bound(m_servers.begin(), m_servers.end(), listing,
			[](const auto& a, const auto& b) { return a.delaySeconds < b.delaySeconds; });
	m_servers.insert(place, std::move(listing));
}

void ServerBrowser::updateDirectory(double nowSeconds) {
	if (!m_directory) return;
	m_directory->poll(nowSeconds);
	for (const NetSession::Event& event : m_directory->takeEvents()) {
		if (event.kind == NetSession::Event::Kind::Connected) {
			ByteWriter request;
			request.u8(static_cast<uint8_t>(Message::List));
			request.str16(m_search.gameId);
			m_directory->send(kHostPeerId, NetChannel::Reliable, request.data().data(),
					request.data().size());
		} else if (event.kind == NetSession::Event::Kind::Disconnected) {
			leaveDirectory(event.text);
			return;
		}
	}
	if (m_listArrived) {
		leaveDirectory("");
	} else if (nowSeconds >= *m_started + kDirectorySeconds) {
		leaveDirectory("timeout");
	} else {
		m_directory->flush(nowSeconds);
	}
}

void ServerBrowser::leaveDirectory(const std::string& problem) {
	m_problem = problem;
	m_directory->close();
	m_directory.reset();
}

void ServerBrowser::hearDirectory(const uint8_t* data, size_t size) {
	ByteReader reader(data, size);
	uint8_t kind = 0;
	uint16_t count = 0;
	if (m_listArrived || !reader.u8(kind) || kind != static_cast<uint8_t>(Message::Servers) ||
			!reader.u16(count) || count > directory::kMaxServers) {
		return;
	}
	m_listArrived = true;
	for (uint16_t index = 0; index < count; index++) {
		Target target;
		if (!reader.bytes(target.endpoint.address.data(), target.endpoint.address.size()) ||
				!reader.u16(target.endpoint.port) || target.endpoint.port == 0 ||
				!reader.bytes(target.key.data(), target.key.size())) {
			break;
		}
		m_targets.emplace_back(m_now, target);
	}
	const double needed = kMaxAttempts * (kAnswerSeconds + m_targets.size() / kQuestionRate);
	m_deadline = std::max(m_deadline, m_now + needed);
}

}  // namespace bird
