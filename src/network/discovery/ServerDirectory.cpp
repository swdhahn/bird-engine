#include "ServerDirectory.h"

#include <algorithm>
#include <random>
#include <vector>

#include "../../platform/Log.h"
#include "../../util/Utf8.h"
#include "../identity/BanList.h"
#include "../socket/UdpSocket.h"
#include "../wire/NetBuffer.h"
#include "DirectoryProtocol.h"

namespace bird {
namespace {

using directory::Message;

constexpr uint16_t kMaxVisitors = 2048;
/** One household or data centre address may not displace everybody else. */
constexpr size_t kMaxVisitorsPerAddress = 16;
constexpr size_t kMaxServersPerAddress = 8;
/** Time for a visitor to say what they want, and to receive the reply. */
constexpr double kVisitSeconds = 15.0;
constexpr double kQuestionSeconds = 30.0;
constexpr double kAnswerSeconds = 2.0;
constexpr int kMaxMisses = 3;
constexpr double kFlushSeconds = 0.05;
constexpr int kMaxAnswersPerUpdate = 256;

}  // namespace

ServerDirectory::ServerDirectory(const ServerSettings& settings)
	: m_ownSocket(std::make_unique<UdpSocket>(settings.bindAddress)), m_questions(*m_ownSocket) {
	open(settings);
}

ServerDirectory::ServerDirectory(
		const ServerSettings& settings, NetSocket& visitors, NetSocket& questions)
	: m_questions(questions), m_session(visitors) {
	open(settings);
}

void ServerDirectory::open(const ServerSettings& settings) {
	ServerSettings service;
	service.name = "Bird directory";
	service.bindAddress = settings.bindAddress;
	service.port = settings.port;
	service.identityFile = settings.identityFile;
	service.gameId = directory::kGameId;
	service.maxPlayers = kMaxVisitors;
	service.dedicated = true;
	service.identityProviders.clear();
	service.allowGuests = true;
	service.hidesPlayers = true;
	service.timeoutSeconds = 15.0f;
	m_session.setMessageHandler(
			[this](uint32_t peerId, NetChannel channel, const uint8_t* data, size_t size) {
				if (channel != NetChannel::Reliable || !handle(peerId, data, size)) {
					m_session.kick(peerId, "invalid request");
				}
			});
	m_session.host(service);
}

size_t ServerDirectory::count() const {
	return static_cast<size_t>(std::count_if(m_visitors.begin(), m_visitors.end(),
			[](const auto& entry) { return entry.second.reachable; }));
}

void ServerDirectory::update(double nowSeconds) {
	m_now = nowSeconds;
	m_session.poll(nowSeconds);
	for (const NetSession::Event& event : m_session.takeEvents()) {
		if (event.kind == NetSession::Event::Kind::PeerJoined &&
				m_visitors.count(event.peerId) == 0) {
			welcome(event.peerId, nowSeconds);
		} else if (event.kind == NetSession::Event::Kind::PeerLeft) {
			m_visitors.erase(event.peerId);
		}
	}
	receiveAnswers(nowSeconds);
	std::vector<uint32_t> overdue;
	for (auto& [peerId, visitor] : m_visitors) {
		if (visitor.announced) {
			if (nowSeconds >= visitor.nextQuestion) question(peerId, visitor, nowSeconds);
		} else if (nowSeconds >= visitor.deadline) {
			overdue.push_back(peerId);
		}
	}
	for (const uint32_t peerId : overdue) m_session.kick(peerId, "timeout");
	if (nowSeconds < m_nextFlush) return;
	m_nextFlush = nowSeconds + kFlushSeconds;
	m_session.flush(nowSeconds);
}

void ServerDirectory::welcome(uint32_t peerId, double nowSeconds) {
	const NetEndpoint endpoint = m_session.peerEndpoint(peerId);
	const std::string address = BanList::addressOf(endpoint);
	const auto present = std::count_if(m_visitors.begin(), m_visitors.end(),
			[&](const auto& entry) { return entry.second.address == address; });
	if (static_cast<size_t>(present) >= kMaxVisitorsPerAddress) {
		m_session.kick(peerId, "too many connections from one address");
		return;
	}
	Visitor& visitor = m_visitors[peerId];
	visitor.address = address;
	visitor.deadline = nowSeconds + kVisitSeconds;
}

bool ServerDirectory::handle(uint32_t peerId, const uint8_t* data, size_t size) {
	// A quick request precedes the event of the arrival, which follows after poll().
	if (m_visitors.count(peerId) == 0) welcome(peerId, m_now);
	const auto entry = m_visitors.find(peerId);
	if (entry == m_visitors.end()) return true;	 // refused above
	switch (static_cast<Message>(data[0])) {
		case Message::Announce:
			return announce(entry->second, peerId, data + 1, size - 1);
		case Message::List:
			return list(entry->second, peerId, data + 1, size - 1);
		default:
			return false;
	}
}

bool ServerDirectory::announce(
		Visitor& visitor, uint32_t peerId, const uint8_t* data, size_t size) {
	ByteReader reader(data, size);
	uint16_t port = 0;
	ServerPublicKey key{};
	std::string gameId;
	if (visitor.announced || !reader.u16(port) || port == 0 ||
			!reader.bytes(key.data(), key.size()) || !reader.str16(gameId) || !reader.exhausted() ||
			!(gameId.empty() || utf8::isPrintable(gameId, query::kMaxTextBytes))) {
		return false;
	}
	const auto servers = std::count_if(m_visitors.begin(), m_visitors.end(), [&](const auto& item) {
		return item.second.announced && item.second.address == visitor.address;
	});
	if (static_cast<size_t>(servers) >= kMaxServersPerAddress) {
		m_session.kick(peerId, "too many servers at one address");
		return true;
	}
	visitor.announced = true;
	// The address comes from the connection: a server can speak for itself only.
	visitor.server = m_session.peerEndpoint(peerId);
	visitor.server.port = port;
	visitor.key = key;
	visitor.gameId = gameId;
	visitor.nextQuestion = m_now;
	return true;
}

bool ServerDirectory::list(Visitor& visitor, uint32_t peerId, const uint8_t* data, size_t size) {
	ByteReader reader(data, size);
	std::string gameId;
	if (visitor.announced || visitor.answeredList || !reader.str16(gameId) || !reader.exhausted()) {
		return false;
	}
	visitor.answeredList = true;
	std::vector<const Visitor*> matching;
	for (const auto& [id, other] : m_visitors) {
		if (other.reachable && other.gameId == gameId) matching.push_back(&other);
	}
	// When not all fit, everyone has the same chance to appear.
	std::shuffle(matching.begin(), matching.end(), std::random_device());
	matching.resize(std::min(matching.size(), directory::kMaxServers));
	ByteWriter reply;
	reply.reserve(3 + matching.size() * 50);
	reply.u8(static_cast<uint8_t>(Message::Servers));
	reply.u16(static_cast<uint16_t>(matching.size()));
	for (const Visitor* server : matching) {
		reply.bytes(server->server.address.data(), server->server.address.size());
		reply.u16(server->server.port);
		reply.bytes(server->key.data(), server->key.size());
	}
	m_session.send(peerId, NetChannel::Reliable, reply.data().data(), reply.data().size());
	return true;
}

void ServerDirectory::question(uint32_t peerId, Visitor& visitor, double nowSeconds) {
	if (visitor.awaiting && ++visitor.misses >= kMaxMisses) {
		visitor.awaiting = false;
		visitor.misses = 0;
		visitor.nextQuestion = nowSeconds + kQuestionSeconds;
		report(peerId, visitor, false);
		return;
	}
	randomBytes(visitor.pending.data(), visitor.pending.size());
	visitor.awaiting = true;
	visitor.nextQuestion = nowSeconds + kAnswerSeconds;
	const auto datagram = query::writeQuestion({visitor.pending, visitor.gameId});
	m_questions.send(visitor.server, datagram.data(), datagram.size());
}

void ServerDirectory::receiveAnswers(double nowSeconds) {
	uint8_t buffer[kNetMaxDatagram];
	NetEndpoint from;
	size_t size = 0;
	for (int count = 0; count < kMaxAnswersPerUpdate; count++) {
		if (!m_questions.receive(from, buffer, sizeof(buffer), size)) return;
		const auto id = query::readAnswerId(buffer, size);
		if (!id) continue;
		const auto asked = std::find_if(m_visitors.begin(), m_visitors.end(), [&](const auto& it) {
			return it.second.awaiting && it.second.pending == *id && it.second.server == from;
		});
		if (asked == m_visitors.end()) continue;
		Visitor& visitor = asked->second;
		const auto answer = query::readAnswer(buffer, size);
		if (!answer || answer->key != visitor.key || answer->info.gameId != visitor.gameId)
			continue;
		visitor.awaiting = false;
		visitor.misses = 0;
		visitor.nextQuestion = nowSeconds + kQuestionSeconds;
		report(asked->first, visitor, true);
	}
}

void ServerDirectory::report(uint32_t peerId, Visitor& visitor, bool reachable) {
	if (reachable != visitor.reachable) {
		platform::log(platform::LogLevel::Info, std::string(reachable ? "Listed " : "Removed ") +
														visitor.server.toString() + ", game '" +
														visitor.gameId + "'");
	}
	visitor.reachable = reachable;
	const uint8_t message[] = {static_cast<uint8_t>(Message::Reachable), uint8_t{reachable}};
	m_session.send(peerId, NetChannel::Reliable, message, sizeof(message));
}

}  // namespace bird
