#include "NetSession.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <iterator>
#include <stdexcept>
#include <thread>
#include <utility>

#include "../../platform/Log.h"
#include "../../util/Utf8.h"
#include "../NetErrors.h"
#include "../discovery/ServerQuery.h"
#include "../identity/DeviceIdentity.h"
#include "../socket/HostAddress.h"
#include "../socket/ThreadedUdpSocket.h"
#include "../wire/NetBuffer.h"

namespace bird {
namespace {

/** First byte of every message inside a connection. */
enum class Envelope : uint8_t {
	Game = 0,
	Login = 1,
	Welcome = 2,
	PeerJoined = 3,
	PeerLeft = 4,
	Disconnect = 5,
	ClockPing = 6,
	ClockPong = 7,
	Replication = 8,
	PeerLost = 9,
	PeerReturned = 10,
	Notice = 11,
};

constexpr double kLoginSeconds = 10.0;
constexpr double kClosingSeconds = 1.0;
constexpr double kClockPingSeconds = 0.2;
constexpr size_t kMaxNameBytes = 32;
constexpr size_t kMaxNoticeBytes = 500;
/** Beyond this, a server's clock is a lie rather than a long session. */
constexpr double kLatestServerSeconds = 1.0e9;
constexpr const char* kFailedMessage = "failed message";
/** Each answer costs a signature, about 50 microseconds. */
constexpr double kAnswersPerSecond = 100.0;
/** Room for an identity proof, since external services issue long tokens. */
constexpr size_t kMaxLoginBytes = 16 * 1024;
constexpr size_t kMaxLoginsPending = 64;
constexpr size_t kLocalBudget = 64 * 1024;
/** Bounds one poll() even when datagrams arrive faster than they are handled. */
constexpr int kMaxDatagramsPerPoll = 8192;
constexpr int kFarewellCopies = 3;
/** Fixed, so that a rehearsed bad connection repeats itself. */
constexpr uint32_t kSimulatorSeed = 1;
/** Marks the tags of replication messages within a connection. */
constexpr uint32_t kReplicationTag = NetSession::kMaxTag + 1u;

/** What a recording may contain. Anything else, above all a login, stays out. */
bool recordable(NetRole role, uint8_t kind) {
	switch (static_cast<Envelope>(kind)) {
		case Envelope::Game:
		case Envelope::Replication:
			return true;
		case Envelope::Welcome:
		case Envelope::PeerJoined:
		case Envelope::PeerLeft:
		case Envelope::PeerLost:
		case Envelope::PeerReturned:
		case Envelope::Notice:
		case Envelope::Disconnect:
		case Envelope::ClockPong:
			return role == NetRole::Client;
		case Envelope::Login:
		case Envelope::ClockPing:
			break;
	}
	return false;
}

constexpr const char* kUnidentified = "identity not verified";
constexpr const char* kUnproven = "cannot prove the player's identity";
/** A thousand years, so that no sum overflows. */
constexpr int64_t kLongestBanSeconds = 1000ll * 366 * 24 * 3600;

std::string bannedText(const Ban& ban) {
	return ban.reason.empty() ? "banned" : "banned: " + ban.reason;
}

void requireSendable(NetChannel channel, const uint8_t* data, size_t size, uint32_t tag) {
	const size_t limit = channel == NetChannel::Reliable ? NetSession::kMaxReliable
														 : NetSession::kMaxUnreliable;
	if (data == nullptr || size == 0 || size > limit) {
		throw std::invalid_argument("NetSession: message is empty or too large");
	}
	if (tag > NetSession::kMaxTag) throw std::invalid_argument("NetSession: tag is too large");
}

ByteWriter beginMessage(Envelope kind) {
	ByteWriter writer;
	writer.u8(static_cast<uint8_t>(kind));
	return writer;
}

void sendReliable(NetConnection& connection, const ByteWriter& writer) {
	connection.sendReliable(writer.data().data(), writer.data().size());
}

void sendUnreliable(NetConnection& connection, const ByteWriter& writer) {
	connection.sendUnreliable(writer.data().data(), writer.data().size());
}

/** What a stranger gives as a reason, provided that it is safe to print. */
bool readReason(ByteReader& reader, std::string& out) {
	if (!reader.str16(out)) return false;
	if (!utf8::isPrintable(out, kMaxNoticeBytes)) out = "disconnected";
	return true;
}

/**
 * Lets game code handle data from another machine. An exception must not end
 * the program, or strangers could provoke one.
 * @return Why the link must end, or an empty text.
 */
template <typename Handler>
std::string contain(const Handler& handler) {
	try {
		return handler();
	} catch (const std::exception& error) {
		platform::log(platform::LogLevel::Error,
				std::string("A message from another machine failed: ") + error.what());
		return kFailedMessage;
	}
}

bool readSecret(ByteReader& reader, SecretString& out) {
	std::string text;
	const bool valid = reader.str16(text);
	out = text;
	wipeMemory(text.data(), text.size());
	return valid;
}

uint64_t bitsOf(double value) {
	uint64_t bits = 0;
	std::memcpy(&bits, &value, sizeof(bits));
	return bits;
}

double fromBits(uint64_t bits) {
	double value = 0.0;
	std::memcpy(&value, &bits, sizeof(value));
	return value;
}

void requireName(const std::string& name) {
	if (!utf8::isPrintable(name, kMaxNameBytes)) {
		throw std::invalid_argument("NetSession: a player name holds 1 to 32 printable bytes");
	}
}

/** Resolves on a detached worker, so abandoning a join never waits for DNS. */
std::future<NetEndpoint> resolveLater(const std::string& host, uint16_t port) {
	std::promise<NetEndpoint> promise;
	std::future<NetEndpoint> future = promise.get_future();
	try {
		promise.set_value(NetEndpoint::parse(host, port));
		return future;
	} catch (const NetAddressError&) {
		// Not numeric; DNS is required.
	}
	std::thread([host, port, promise = std::move(promise)]() mutable {
		try {
			promise.set_value(NetEndpoint::resolve(host, port));
		} catch (...) {
			promise.set_exception(std::current_exception());
		}
	}).detach();
	return future;
}

/**
 * Verifies on a detached worker. Unlike the future of std::async, this one
 * does not block when discarded, so closing a session never waits for Argon2id.
 */
std::future<bool> verifyLater(std::string hash, SecretString password) {
	std::promise<bool> promise;
	std::future<bool> future = promise.get_future();
	std::thread([hash = std::move(hash), password = std::move(password),
						promise = std::move(promise)]() mutable {
		try {
			const bool correct = verifyPassword(hash, password.text());
			password.clear();
			promise.set_value(correct);
		} catch (...) {
			password.clear();
			promise.set_exception(std::current_exception());
		}
	}).detach();
	return future;
}

template <typename T>
bool ready(const std::future<T>& future) {
	return future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

}  // namespace

NetSession::NetSession() {
	registerIdentityProvider(std::make_shared<DeviceIdentity>());
}

NetSession::NetSession(NetSocket& socket) : NetSession() {
	m_injectedSocket = &socket;
}

NetSession::~NetSession() {
	m_dispatching = false;
	close();
}

void NetSession::requireOffline() const {
	if (m_role != NetRole::Offline) {
		throw std::logic_error("NetSession: a session is already active");
	}
	// A game that reconnects by itself must not reach the network from a replay.
	if (m_replay) throw std::logic_error("NetSession: a replay opens no other session");
}

void NetSession::openSocket(const std::string& bindAddress, uint16_t port) {
	if (m_injectedSocket != nullptr) {
		m_socket = std::make_unique<NetSimulator>(*m_injectedSocket, m_conditions, kSimulatorSeed);
		return;
	}
	m_ownedSocket = std::make_unique<ThreadedUdpSocket>(bindAddress, port);
	m_socket = std::make_unique<NetSimulator>(*m_ownedSocket, m_conditions, kSimulatorSeed);
}

void NetSession::setSimulatedConditions(const NetConditions& conditions) {
	NetSimulator::requireValid(conditions);
	m_conditions = conditions;
	if (m_socket) m_socket->setConditions(conditions);
}

void NetSession::host(const ServerSettings& settings, const std::string& playerName) {
	requireOffline();
	if (!(settings.tickRate > 0.0f) || !(settings.timeoutSeconds > 0.0f) ||
			!(settings.interpolationDelay >= 0.0f) || !(settings.viewDistance >= 0.0f) ||
			!std::isfinite(settings.viewDistance) || !(settings.maxRewind >= 0.0f) ||
			!(settings.maxRewind <= 1.0f) || !(settings.loadSeconds > 0.0f) ||
			!std::isfinite(settings.loadSeconds) || settings.maxPlayers == 0 ||
			!(settings.reconnectSeconds >= 0.0f) || !std::isfinite(settings.reconnectSeconds) ||
			(settings.identityProviders.empty() && !settings.allowGuests)) {
		throw std::invalid_argument("NetSession: invalid server settings");
	}
	if (settings.publicListing) {
		if (!utf8::isPrintable(settings.name, query::kMaxTextBytes) ||
				settings.gameId.size() > query::kMaxTextBytes) {
			throw std::invalid_argument(
					"NetSession: a public server needs a name and a game id of at most 64 bytes");
		}
		if (!settings.directory.empty()) HostAddress::parse(settings.directory, 1);
	} else if (!settings.directory.empty()) {
		throw std::invalid_argument("NetSession: a directory requires publicListing");
	}
	if (!settings.dedicated) requireName(playerName);
	auto identity = std::make_unique<ServerIdentity>(
			settings.identityFile.empty() ? ServerIdentity::generate()
										  : ServerIdentity::loadOrCreate(settings.identityFile));
	auto bans = std::make_unique<BanList>(settings.banFile);
	auto whitelist = std::make_unique<Whitelist>(settings.whitelistFile);
	openSocket(settings.bindAddress, settings.port);
	m_identity = std::move(identity);
	m_bans = std::move(bans);
	m_whitelist = std::move(whitelist);
	m_serverHandshake = std::make_unique<ServerHandshake>(*m_identity);
	m_serverKey = m_identity->publicKey();
	m_settings = settings;
	m_role = NetRole::Host;
	m_epoch++;
	m_localPeerId = kHostPeerId;
	if (settings.dedicated) return;
	m_roster[kHostPeerId] = playerName;
	const auto device = std::dynamic_pointer_cast<DeviceIdentity>(
			m_providers.at(DeviceIdentity::kName));
	const auto& accepted = settings.identityProviders;
	if (device && std::count(accepted.begin(), accepted.end(), DeviceIdentity::kName) > 0) {
		try {
			m_hostPlayerId = std::string(DeviceIdentity::kName) + ":" + device->idFor(m_serverKey);
		} catch (const NetCryptoError& error) {
			// Players can still join; only the host's own progress has no name.
			platform::log(platform::LogLevel::Warning, error.what());
		}
	}
}

void NetSession::join(const JoinSettings& settings) {
	requireOffline();
	requireName(settings.playerName);
	if (settings.host.empty() || settings.port == 0 || !(settings.timeoutSeconds > 0.0f)) {
		throw std::invalid_argument("NetSession: invalid join settings");
	}
	if (!settings.fingerprint.empty()) parseFingerprint(settings.fingerprint);
	if (!settings.identityProvider.empty() && m_providers.count(settings.identityProvider) == 0) {
		throw std::invalid_argument(
				"NetSession: unknown identity provider '" + settings.identityProvider + "'");
	}
	if (!m_knownServers || m_knownServersFile != settings.knownServersFile) {
		m_knownServers = std::make_unique<KnownServers>(settings.knownServersFile);
		m_knownServersFile = settings.knownServersFile;
	}
	openSocket("", 0);
	m_settings = {};  // an earlier server's rate could be too slow even for a login
	m_join = settings;
	m_role = NetRole::Client;
	m_epoch++;
	m_resolution = resolveLater(settings.host, settings.port);
}

void NetSession::rejoin(SecretString password) {
	requireOffline();
	if (m_join.host.empty()) throw std::logic_error("NetSession: no server to return to");
	JoinSettings settings = m_join;
	settings.password = std::move(password);
	join(settings);
}

void NetSession::registerIdentityProvider(std::shared_ptr<IdentityProvider> provider) {
	if (!provider || !utf8::isPrintable(provider->name(), kMaxNameBytes)) {
		throw std::invalid_argument("NetSession: an identity provider needs a valid name");
	}
	m_providers[provider->name()] = std::move(provider);
}

void NetSession::requireHosting() const {
	if (m_role != NetRole::Host) throw std::logic_error("NetSession: only a host decides who may enter");
}

std::string NetSession::playerId(uint32_t peerId) const {
	if (m_role != NetRole::Host) return "";
	if (peerId == kHostPeerId) return m_hostPlayerId;
	const auto peer = m_peers.find(peerId);
	return peer != m_peers.end() && m_roster.count(peerId) != 0 ? peer->second->playerId : "";
}

void NetSession::ban(
		uint32_t peerId, const std::string& reason, int64_t seconds, bool address) {
	requireHosting();
	const auto entry = m_peers.find(peerId);
	if (entry == m_peers.end() || m_roster.count(peerId) == 0) {
		throw std::invalid_argument("NetSession: no such player to ban");
	}
	if (seconds < 0) throw std::invalid_argument("NetSession: a ban cannot last less than 0 s");
	const Peer& peer = *entry->second;
	const auto now = static_cast<int64_t>(std::time(nullptr));
	Ban ban;
	ban.playerId = peer.playerId;
	if (address || peer.playerId.empty()) ban.address = BanList::addressOf(peer.endpoint);
	ban.name = peer.name;
	ban.reason = reason;
	ban.until = seconds == 0 ? 0 : now + std::min(seconds, kLongestBanSeconds);
	kick(peerId, bannedText(ban));
	m_bans->add(ban, now);
}

bool NetSession::unban(const std::string& playerIdOrAddress) {
	requireHosting();
	return m_bans->remove(playerIdOrAddress);
}

const std::vector<Ban>& NetSession::bans() const {
	requireHosting();
	return m_bans->entries();
}

void NetSession::allow(const std::string& playerId, const std::string& name) {
	requireHosting();
	m_whitelist->add({playerId, name});
}

bool NetSession::disallow(const std::string& playerId) {
	requireHosting();
	return m_whitelist->remove(playerId);
}

const std::vector<WhitelistEntry>& NetSession::allowed() const {
	requireHosting();
	return m_whitelist->entries();
}

uint32_t NetSession::linkNumber(uint32_t peerId) const {
	const auto peer = m_peers.find(peerId);
	return peer != m_peers.end() && peer->second->state == PeerState::Joined
				   ? peer->second->linkNumber
				   : 0;
}

void NetSession::record(const std::string& path) {
	if (m_role == NetRole::Offline || m_polled || m_replay) {
		throw std::logic_error("NetSession: recording must begin together with a session");
	}
	RecordingHeader header;
	header.hosting = m_role == NetRole::Host;
	if (header.hosting) {
		header.settings = m_settings;
		const auto local = m_roster.find(kHostPeerId);
		if (local != m_roster.end()) header.playerName = local->second;
		header.playerId = m_hostPlayerId;
	} else {
		header.settings.port = m_join.port;
		header.settings.gameId = m_join.gameId;
	}
	m_recorder = std::make_unique<SessionRecorder>(path, header);
}

void NetSession::replay(std::unique_ptr<SessionReplay> recording) {
	requireOffline();
	if (!recording) throw std::invalid_argument("NetSession: no recording to replay");
	const RecordingHeader& header = recording->header();
	m_settings = header.settings;
	m_localPeerId = kHostPeerId;
	m_epoch++;
	if (header.hosting) {
		m_role = NetRole::Host;
		if (!m_settings.dedicated) m_roster[kHostPeerId] = header.playerName;
		m_hostPlayerId = header.playerId;
		m_bans = std::make_unique<BanList>();
		m_whitelist = std::make_unique<Whitelist>();
	} else {
		m_role = NetRole::Client;
		m_join = JoinSettings();
		m_join.port = m_settings.port;
		m_join.gameId = m_settings.gameId;
		addPeer(kHostPeerId, NetEndpoint(), SessionKeys(), 0.0);
	}
	m_replay = std::move(recording);
}

void NetSession::_recordInput(uint32_t netId, const uint8_t* bytes, uint16_t bitCount) {
	if (m_recorder) m_recorder->input(netId, bytes, bitCount);
}

void NetSession::recordDelay(const Peer& peer) {
	if (m_recorder && m_role == NetRole::Host && peer.state == PeerState::Joined) {
		m_recorder->delay(peer.id, peer.connection->stats().rttSeconds);
	}
}

NetSession::Peer& NetSession::addPeer(
		uint32_t id, const NetEndpoint& endpoint, const SessionKeys& keys, double nowSeconds) {
	NetConnectionSettings settings;
	settings.timeoutSeconds =
			m_role == NetRole::Host ? m_settings.timeoutSeconds : m_join.timeoutSeconds;
	auto peer = std::make_unique<Peer>();
	peer->id = id;
	peer->endpoint = endpoint;
	peer->deadline = nowSeconds + kLoginSeconds;
	peer->challenge = keys.identityChallenge;
	peer->connection = std::make_unique<NetConnection>(
			keys, nowSeconds, settings, [this, endpoint](const uint8_t* data, size_t size) {
				if (m_socket) m_socket->send(endpoint, data, size);	 // none in a replay
			});
	Peer& stored = *peer;
	m_peers[id] = std::move(peer);
	return stored;
}

void NetSession::poll(double nowSeconds) {
	if (!std::isfinite(nowSeconds)) {
		throw std::invalid_argument("NetSession: clock is non-finite");
	}
	if (m_role == NetRole::Offline) return;
	if (m_dispatching) throw std::logic_error("NetSession: poll() called from a message handler");
	struct FlagScope {
		bool& flag;
		explicit FlagScope(bool& target) : flag(target) {
			flag = true;
		}
		~FlagScope() {
			flag = false;
		}
	};
	const FlagScope polling(m_polling);
	m_polled = true;
	m_now = nowSeconds;
	if (m_recorder) m_recorder->frame(nowSeconds);
	if (m_socket) m_socket->update(nowSeconds);
	if (m_role == NetRole::Client) advanceJoin(nowSeconds);
	if (m_role == NetRole::Offline) return;

	{
		// Handlers may end the session; that takes effect once dispatch is over.
		const FlagScope dispatching(m_dispatching);
		if (m_replay) {
			receiveRecorded(nowSeconds);
		} else {
			receiveDatagrams(nowSeconds);
		}
		deliverLocalMessages();
		if (m_role == NetRole::Host && !m_replay && !m_pendingEnd.has_value()) {
			advanceVerification(nowSeconds);
			advanceIdentification(nowSeconds);
		}
	}
	if (m_pendingEnd.has_value()) {
		const std::string reason = *m_pendingEnd;
		if (reason.empty()) {
			close();
		} else {
			endClientSession(reason);
		}
		return;
	}
	removeDeparted(nowSeconds);
	for (const auto& [id, peer] : m_peers) recordDelay(*peer);
}

void NetSession::receiveRecorded(double nowSeconds) {
	for (const RecordedEvent& event : m_replay->events()) {
		if (m_pendingEnd.has_value()) return;
		if (event.kind == RecordedEvent::Kind::Ended) {
			m_pendingEnd = event.text;
			return;
		}
		if (event.kind == RecordedEvent::Kind::Joined && m_role == NetRole::Host &&
				m_peers.count(event.peerId) == 0) {
			Peer& peer = addPeer(event.peerId, NetEndpoint(), SessionKeys(), nowSeconds);
			peer.name = event.text;
			peer.playerId = event.playerId;
			admit(peer, nowSeconds);
			continue;
		}
		const auto entry = m_peers.find(event.peerId);
		if (entry == m_peers.end()) continue;
		Peer& peer = *entry->second;
		if (event.kind == RecordedEvent::Kind::Delay) {
			peer.recordedDelay = event.seconds;
		} else if (event.kind == RecordedEvent::Kind::Left) {
			announceDeparture(peer, event.text);
			peer.state = PeerState::Closing;
		} else if (event.kind == RecordedEvent::Kind::Lost) {
			hold(peer, event.text, nowSeconds);
		} else if (event.kind == RecordedEvent::Kind::Returned) {
			if (peer.state == PeerState::Away) announceReturn(peer);
		} else if (event.kind == RecordedEvent::Kind::Message &&
				   recordable(m_role, event.envelope)) {
			std::vector<uint8_t> message{event.envelope};
			message.insert(message.end(), event.bytes.begin(), event.bytes.end());
			dispatch(peer, event.channel, message.data(), message.size(), nowSeconds);
		}
	}
}

void NetSession::receiveDatagrams(double nowSeconds) {
	uint8_t buffer[kNetMaxDatagram];
	NetEndpoint from;
	size_t size = 0;
	for (int count = 0; count < kMaxDatagramsPerPoll; count++) {
		if (m_pendingEnd.has_value() || !m_socket->receive(from, buffer, sizeof(buffer), size)) {
			return;
		}
		if (m_role == NetRole::Client) {
			if (from != m_serverEndpoint) continue;
			if (m_clientHandshake) {
				m_clientHandshake->handle(buffer, size, nowSeconds);
				finishHandshake(nowSeconds);
				continue;
			}
		} else if (query::isQuestion(buffer, size)) {
			answerQuestion(from, buffer, size, nowSeconds);
			continue;
		} else if (handshake::isHandshakePacket(buffer, size)) {
			const std::optional<SessionKeys> keys = m_serverHandshake->handle(
					from, buffer, size, nowSeconds, [&](const uint8_t* data, size_t length) {
						m_socket->send(from, data, length);
					});
			if (!keys) continue;
			const auto previous = m_peerByEndpoint.find(from);
			if (previous != m_peerByEndpoint.end()) {
				// The program behind this address restarted.
				const auto peer = m_peers.find(previous->second);
				if (!hold(*peer->second, "reconnected", nowSeconds)) {
					announceDeparture(*peer->second, "reconnected");
					m_peerByEndpoint.erase(previous);
					m_peers.erase(peer);
				}
			}
			const auto waiting =
					std::count_if(m_peers.begin(), m_peers.end(), [](const auto& entry) {
						return entry.second->state != PeerState::Joined &&
							   entry.second->state != PeerState::Away;
					});
			if (static_cast<size_t>(waiting) >= kMaxLoginsPending) continue;
			const uint32_t id = m_nextPeerId++;
			addPeer(id, from, *keys, nowSeconds);
			m_peerByEndpoint[from] = id;
			continue;
		}
		Peer* peer = nullptr;
		if (m_role == NetRole::Client) {
			peer = m_peers.empty() ? nullptr : m_peers.begin()->second.get();
		} else {
			const auto entry = m_peerByEndpoint.find(from);
			if (entry != m_peerByEndpoint.end()) peer = m_peers.at(entry->second).get();
		}
		if (peer == nullptr) continue;
		peer->connection->receive(buffer, size, nowSeconds,
				[&](NetChannel channel, const uint8_t* data, size_t length) {
					if (!m_pendingEnd.has_value()) {
						dispatch(*peer, channel, data, length, nowSeconds);
					}
				});
	}
}

void NetSession::answerQuestion(
		const NetEndpoint& from, const uint8_t* data, size_t size, double nowSeconds) {
	if (!m_settings.publicListing) return;
	const auto question = query::readQuestion(data, size);
	if (!question || question->gameId != m_settings.gameId ||
			!m_answerLimit.admit(0, kAnswersPerSecond, nowSeconds)) {
		return;
	}
	query::ServerInfo info;
	info.name = m_settings.name;
	if (utf8::isPrintable(m_settings.scene, query::kMaxTextBytes)) info.level = m_settings.scene;
	info.gameId = m_settings.gameId;
	info.players = static_cast<uint16_t>(m_roster.size());
	info.maxPlayers = m_settings.maxPlayers;
	info.passwordRequired = !m_settings.passwordHash.empty();
	const auto answer = query::writeAnswer(question->id, info, *m_identity);
	m_socket->send(from, answer.data(), answer.size());
}

void NetSession::announce(const std::string& text) {
	if (m_role != NetRole::Host) throw std::logic_error("NetSession: only a host gives notice");
	if (!utf8::isPrintable(text, kMaxNoticeBytes)) {
		throw std::invalid_argument("NetSession: a notice is one line of at most 500 bytes");
	}
	ByteWriter notice = beginMessage(Envelope::Notice);
	notice.str16(text);
	tellOthers(kHostPeerId, notice.data());
	m_events.push_back({Event::Kind::Notice, kHostPeerId, text, ""});
}

NetEndpoint NetSession::peerEndpoint(uint32_t peerId) const {
	const auto peer = m_peers.find(peerId);
	return peer == m_peers.end() ? NetEndpoint{} : peer->second->endpoint;
}

void NetSession::dispatch(
		Peer& peer, NetChannel channel, const uint8_t* data, size_t size, double nowSeconds) {
	if (peer.state == PeerState::Closing) return;
	const uint8_t kind = data[0];
	if (m_recorder && recordable(m_role, kind) &&
			(m_role == NetRole::Client || peer.state == PeerState::Joined)) {
		recordDelay(peer);
		m_recorder->message(peer.id, channel, kind, data + 1, size - 1);
	}
	if (m_role == NetRole::Host) {
		dispatchOnHost(peer, kind, channel, data + 1, size - 1, nowSeconds);
	} else {
		dispatchOnClient(peer, kind, channel, data + 1, size - 1, nowSeconds);
	}
}

void NetSession::dispatchOnHost(Peer& peer, uint8_t kind, NetChannel channel, const uint8_t* data,
		size_t size, double nowSeconds) {
	if (peer.state == PeerState::AwaitingLogin && kind == static_cast<uint8_t>(Envelope::Login)) {
		receiveLogin(peer, data, size, nowSeconds);
		return;
	}
	if (kind == static_cast<uint8_t>(Envelope::Disconnect)) {
		announceDeparture(peer, "left");
		peer.password.clear();
		peer.state = PeerState::Closing;
		peer.deadline = nowSeconds;	 // nothing more to say; remove at the end of this poll
		return;
	}
	if (peer.state != PeerState::Joined) return;
	if (kind == static_cast<uint8_t>(Envelope::Game)) {
		if (size == 0 || !m_handler) return;
		const std::string failure = contain([&] {
			m_handler(peer.id, channel, data, size);
			return std::string();
		});
		if (!failure.empty()) beginClosing(peer, failure, nowSeconds);
		return;
	}
	if (kind == static_cast<uint8_t>(Envelope::Replication)) {
		if (!m_replicationHandler) return;
		const std::string failure =
				contain([&] { return m_replicationHandler(peer.id, data, size); });
		if (!failure.empty()) beginClosing(peer, failure, nowSeconds);
		return;
	}
	if (kind == static_cast<uint8_t>(Envelope::ClockPing)) {
		ByteReader reader(data, size);
		uint64_t sentAt = 0;
		if (!reader.u64(sentAt) || !reader.exhausted()) return;
		ByteWriter pong = beginMessage(Envelope::ClockPong);
		pong.u64(sentAt);
		pong.u64(bitsOf(m_simulationSeconds));
		sendUnreliable(*peer.connection, pong);
	}
}

void NetSession::receiveLogin(Peer& peer, const uint8_t* data, size_t size, double nowSeconds) {
	ByteReader reader(data, size);
	SecretString password;
	std::string gameId;
	std::string proof;
	if (size > kMaxLoginBytes || !reader.str16(peer.name) || !readSecret(reader, password) ||
			!reader.str16(gameId) || !reader.str16(peer.provider) || !reader.str16(proof) ||
			!reader.exhausted() || !utf8::isPrintable(peer.name, kMaxNameBytes) ||
			!(peer.provider.empty() ? proof.empty() : utf8::isPrintable(peer.provider, kMaxNameBytes)) ||
			proof.size() > IdentityProvider::kMaxProofBytes) {
		beginClosing(peer, "invalid login", nowSeconds);
		return;
	}
	if (gameId != m_settings.gameId) {
		beginClosing(peer, "different game version", nowSeconds);
		return;
	}
	peer.proof.assign(proof.begin(), proof.end());
	if (m_settings.passwordHash.empty()) {
		peer.state = PeerState::AwaitingIdentity;
		return;
	}
	peer.password = std::move(password);
	peer.state = PeerState::AwaitingPassword;
}

/**
 * Argon2id is deliberately slow and hungry, so one worker checks one password
 * at a time. The simulation never stalls, and guessing stays slow.
 */
void NetSession::advanceVerification(double nowSeconds) {
	if (m_verification.has_value()) {
		if (!ready(m_verification->result)) return;
		const bool correct = m_verification->result.get();
		const auto peer = m_peers.find(m_verification->peerId);
		m_verification.reset();
		if (peer != m_peers.end() && peer->second->state == PeerState::AwaitingPassword) {
			if (correct) {
				peer->second->state = PeerState::AwaitingIdentity;
			} else {
				beginClosing(*peer->second, "wrong password", nowSeconds);
			}
		}
	}
	for (auto& [id, peer] : m_peers) {
		if (peer->state != PeerState::AwaitingPassword) continue;
		Verification verification;
		verification.peerId = id;
		verification.result = verifyLater(m_settings.passwordHash, std::move(peer->password));
		m_verification = std::move(verification);
		return;
	}
}

void NetSession::advanceIdentification(double nowSeconds) {
	// Admission calls game code of the provider and may alter other peers.
	std::vector<uint32_t> waiting;
	for (const auto& [id, peer] : m_peers) {
		if (peer->state == PeerState::AwaitingIdentity) waiting.push_back(id);
	}
	for (const uint32_t id : waiting) {
		Peer& peer = *m_peers.at(id);
		if (!peer.identification.valid()) beginIdentification(peer, nowSeconds);
		if (peer.state != PeerState::AwaitingIdentity) continue;
		if (peer.identification.valid()) {
			if (!ready(peer.identification)) {
				if (nowSeconds >= peer.deadline) beginClosing(peer, kUnidentified, nowSeconds);
				continue;
			}
			try {
				const std::string identity = peer.identification.get();
				if (!utf8::isPrintable(identity, IdentityProvider::kMaxIdBytes)) {
					throw NetError("the provider returned an invalid id");
				}
				peer.playerId = peer.provider + ":" + identity;
			} catch (const std::exception& error) {
				platform::log(platform::LogLevel::Info,
						"Refused the identity of '" + peer.name + "': " + error.what());
				beginClosing(peer, kUnidentified, nowSeconds);
				continue;
			}
		}
		enter(peer, nowSeconds);
	}
}

void NetSession::beginIdentification(Peer& peer, double nowSeconds) {
	if (peer.provider.empty()) {
		if (!m_settings.allowGuests) beginClosing(peer, "identity required", nowSeconds);
		return;
	}
	const auto& accepted = m_settings.identityProviders;
	const auto provider = m_providers.find(peer.provider);
	if (std::find(accepted.begin(), accepted.end(), peer.provider) == accepted.end() ||
			provider == m_providers.end()) {
		beginClosing(peer, "identity provider not accepted", nowSeconds);
		return;
	}
	peer.deadline = nowSeconds + kLoginSeconds;
	try {
		peer.identification = provider->second->verify(
				{peer.challenge, m_serverKey}, std::exchange(peer.proof, {}));
	} catch (const std::exception& error) {
		platform::log(platform::LogLevel::Error,
				"Identity provider '" + peer.provider + "': " + error.what());
	}
	if (!peer.identification.valid()) beginClosing(peer, kUnidentified, nowSeconds);
}

void NetSession::enter(Peer& peer, double nowSeconds) {
	const auto today = static_cast<int64_t>(std::time(nullptr));
	if (const auto ban = m_bans->find(peer.playerId, peer.endpoint, today)) {
		beginClosing(peer, bannedText(*ban), nowSeconds);
		return;
	}
	if (m_settings.whitelist && !m_whitelist->contains(peer.playerId)) {
		if (!peer.playerId.empty()) {
			platform::log(platform::LogLevel::Info,
					"Not on the whitelist: '" + peer.name + "', " + peer.playerId);
			m_events.push_back({Event::Kind::PeerRefused, 0, peer.name, peer.playerId});
		}
		beginClosing(peer, "not on the whitelist", nowSeconds);
		return;
	}
	const auto held = std::find_if(m_peers.begin(), m_peers.end(), [&](const auto& entry) {
		const Peer& other = *entry.second;
		return !peer.playerId.empty() && other.playerId == peer.playerId &&
			   (other.state == PeerState::Joined || other.state == PeerState::Away);
	});
	if (held != m_peers.end()) {
		resume(*held->second, peer, nowSeconds);
	} else {
		admit(peer, nowSeconds);
	}
}

void NetSession::resume(Peer& held, Peer& arriving, double nowSeconds) {
	constexpr const char* kReplaced = "joined from elsewhere";
	const bool linked = held.state == PeerState::Joined;
	if (linked && !hold(held, kReplaced, nowSeconds)) {
		// Places are not held here, so the earlier visit ends and a new one begins.
		beginClosing(held, kReplaced, nowSeconds);
		admit(arriving, nowSeconds);
		return;
	}
	std::swap(held.connection, arriving.connection);
	std::swap(held.endpoint, arriving.endpoint);
	m_peerByEndpoint[held.endpoint] = held.id;
	held.gameOutcomes.clear();
	held.replicationOutcomes.clear();
	announceReturn(held);
	welcome(held);
	arriving.playerId.clear();
	if (linked) {
		// The former connection takes its leave under the unused id.
		m_peerByEndpoint[arriving.endpoint] = arriving.id;
		beginClosing(arriving, kReplaced, nowSeconds);
	} else {
		arriving.state = PeerState::Closing;
		arriving.deadline = nowSeconds;
	}
}

void NetSession::announceReturn(Peer& peer) {
	peer.state = PeerState::Joined;
	peer.linkNumber++;
	if (m_recorder) m_recorder->returned(peer.id);
	ByteWriter returned = beginMessage(Envelope::PeerReturned);
	returned.u32(peer.id);
	tellOthers(peer.id, returned.data());
	m_events.push_back({Event::Kind::PeerReturned, peer.id, peer.name, ""});
}

bool NetSession::hold(Peer& peer, const std::string& reason, double nowSeconds) {
	if (peer.state != PeerState::Joined || peer.playerId.empty() ||
			!(m_settings.reconnectSeconds > 0.0f)) {
		return false;
	}
	peer.state = PeerState::Away;
	peer.deadline = nowSeconds + m_settings.reconnectSeconds;
	releaseEndpoint(peer);
	if (m_recorder) m_recorder->lost(peer.id, reason);
	ByteWriter lost = beginMessage(Envelope::PeerLost);
	lost.u32(peer.id);
	lost.str16(reason);
	tellOthers(peer.id, lost.data());
	m_events.push_back({Event::Kind::PeerLost, peer.id, reason, ""});
	return true;
}

void NetSession::releaseEndpoint(const Peer& peer) {
	const auto entry = m_peerByEndpoint.find(peer.endpoint);
	if (entry != m_peerByEndpoint.end() && entry->second == peer.id) m_peerByEndpoint.erase(entry);
}

void NetSession::tellOthers(uint32_t exceptPeerId, const std::vector<uint8_t>& message) {
	if (m_settings.hidesPlayers) return;
	for (auto& [id, other] : m_peers) {
		if (id != exceptPeerId && other->state == PeerState::Joined) {
			other->connection->sendReliable(message.data(), message.size());
		}
	}
}

void NetSession::admit(Peer& peer, double nowSeconds) {
	if (m_roster.size() >= m_settings.maxPlayers) {
		beginClosing(peer, "server full", nowSeconds);
		return;
	}
	ByteWriter joined = beginMessage(Envelope::PeerJoined);
	joined.u32(peer.id);
	joined.str16(peer.name);
	tellOthers(peer.id, joined.data());
	peer.state = PeerState::Joined;
	peer.linkNumber = 1;
	m_roster[peer.id] = peer.name;
	if (m_recorder) m_recorder->joined(peer.id, peer.name, peer.playerId);
	welcome(peer);
	m_events.push_back({Event::Kind::PeerJoined, peer.id, peer.name, peer.playerId});
}

void NetSession::welcome(Peer& peer) {
	ByteWriter welcome = beginMessage(Envelope::Welcome);
	welcome.u32(peer.id);
	welcome.f32(m_settings.tickRate);
	welcome.f32(m_settings.interpolationDelay);
	welcome.f32(m_settings.loadSeconds);
	welcome.u16(m_settings.maxPlayers);
	welcome.str16(m_settings.name);
	welcome.str16(m_settings.scene);
	const std::map<uint32_t, std::string> alone{{peer.id, peer.name}};
	const auto& present = m_settings.hidesPlayers ? alone : m_roster;
	welcome.u16(static_cast<uint16_t>(present.size()));
	for (const auto& [id, name] : present) {
		welcome.u32(id);
		welcome.str16(name);
	}
	sendReliable(*peer.connection, welcome);
}

void NetSession::dispatchOnClient(Peer& peer, uint8_t kind, NetChannel channel, const uint8_t* data,
		size_t size, double nowSeconds) {
	ByteReader reader(data, size);
	uint32_t id = 0;
	std::string text;
	switch (static_cast<Envelope>(kind)) {
		case Envelope::Game:
			if (!m_admitted || size == 0 || !m_handler || m_pendingEnd.has_value()) return;
			text = contain([&] {
				m_handler(kHostPeerId, channel, data, size);
				return std::string();
			});
			if (!text.empty()) m_pendingEnd = text;
			return;
		case Envelope::Replication:
			if (!m_admitted || !m_replicationHandler || m_pendingEnd.has_value()) return;
			text = contain([&] { return m_replicationHandler(kHostPeerId, data, size); });
			if (!text.empty()) m_pendingEnd = text;
			return;
		case Envelope::Welcome: {
			ServerSettings settings;
			std::map<uint32_t, std::string> roster;
			uint16_t count = 0;
			bool valid = !m_admitted && reader.u32(id) && id != kHostPeerId &&
						 reader.f32(settings.tickRate) && reader.f32(settings.interpolationDelay) &&
						 reader.f32(settings.loadSeconds) && reader.u16(settings.maxPlayers) &&
						 reader.str16(settings.name) && reader.str16(settings.scene) &&
						 reader.u16(count);
			for (uint16_t index = 0; valid && index < count; index++) {
				uint32_t other = 0;
				valid = reader.u32(other) && reader.str16(text) &&
						utf8::isPrintable(text, kMaxNameBytes);
				if (valid) roster[other] = text;
			}
			const auto printable = [](const std::string& name) {
				return name.empty() || utf8::isPrintable(name, name.size());
			};
			if (!valid || !reader.exhausted() || !printable(settings.name) ||
					!printable(settings.scene) || !(settings.tickRate > 0.0f) ||
					settings.tickRate > 240.0f || !std::isfinite(settings.interpolationDelay) ||
					!(settings.interpolationDelay >= 0.0f) ||
					!(settings.loadSeconds > 0.0f) || !std::isfinite(settings.loadSeconds)) {
				m_pendingEnd = "invalid welcome";
				return;
			}
			settings.port = m_join.port;
			settings.gameId = m_join.gameId;
			m_settings = settings;
			m_roster = std::move(roster);
			m_localPeerId = id;
			m_admitted = true;
			m_nextClockPing = nowSeconds;
			peer.state = PeerState::Joined;
			m_events.push_back({Event::Kind::Connected, id, m_settings.scene, ""});
			return;
		}
		case Envelope::PeerJoined:
			if (!reader.u32(id) || !reader.str16(text) || !reader.exhausted() ||
					!utf8::isPrintable(text, kMaxNameBytes)) {
				return;
			}
			m_roster[id] = text;
			m_events.push_back({Event::Kind::PeerJoined, id, text, ""});
			return;
		case Envelope::PeerLeft:
			if (!reader.u32(id) || !readReason(reader, text) || !reader.exhausted()) return;
			if (m_roster.erase(id) > 0) m_events.push_back({Event::Kind::PeerLeft, id, text, ""});
			return;
		case Envelope::PeerLost:
			if (!reader.u32(id) || !readReason(reader, text) || !reader.exhausted()) return;
			if (m_roster.count(id) > 0) m_events.push_back({Event::Kind::PeerLost, id, text, ""});
			return;
		case Envelope::PeerReturned:
			if (!reader.u32(id) || !reader.exhausted() || m_roster.count(id) == 0) return;
			m_events.push_back({Event::Kind::PeerReturned, id, m_roster[id], ""});
			return;
		case Envelope::Notice:
			if (!reader.str16(text) || !reader.exhausted() ||
					!utf8::isPrintable(text, kMaxNoticeBytes)) {
				return;
			}
			m_events.push_back({Event::Kind::Notice, kHostPeerId, text, ""});
			return;
		case Envelope::Disconnect:
			m_pendingEnd = readReason(reader, text) ? text : "disconnected";
			return;
		case Envelope::ClockPong: {
			uint64_t sentBits = 0;
			uint64_t serverBits = 0;
			if (!reader.u64(sentBits) || !reader.u64(serverBits) || !reader.exhausted()) return;
			const double sentAt = fromBits(sentBits);
			const double server = fromBits(serverBits);
			if (!std::isfinite(sentAt) || sentAt > nowSeconds ||
					!(std::fabs(server) <= kLatestServerSeconds)) {
				return;
			}
			m_clock.addSample(sentAt, nowSeconds, server);
			return;
		}
		case Envelope::Login:
		case Envelope::ClockPing:
			return;
	}
}

void NetSession::advanceJoin(double nowSeconds) {
	if (!m_joinStarted) {
		m_joinStarted = true;
		m_joinDeadline = nowSeconds + m_join.timeoutSeconds;
	}
	if (m_admitted) {
		m_clock.update(nowSeconds);
		return;
	}
	if (m_replay) return;  // the recording knows how the attempt ended
	if (nowSeconds > m_joinDeadline) {
		endClientSession("timeout");
		return;
	}
	if (m_resolution.valid() && ready(m_resolution)) {
		try {
			m_serverEndpoint = m_resolution.get();
		} catch (const NetError&) {
			endClientSession("unknown host");
			return;
		}
		std::optional<ServerPublicKey> expected =
				m_knownServers->find(m_join.host + ":" + std::to_string(m_join.port));
		if (!m_join.fingerprint.empty()) {
			const ServerPublicKey wanted = parseFingerprint(m_join.fingerprint);
			// A search may have met an impostor, so what the file remembers prevails.
			if (expected && *expected != wanted && !m_join.knownServersFile.empty()) {
				endClientSession("server identity changed");
				return;
			}
			expected = wanted;
		}
		m_clientHandshake = std::make_unique<ClientHandshake>(
				nowSeconds, m_joinDeadline - nowSeconds, expected);
	}
	if (m_proof.valid()) advanceLogin();
	if (m_clientHandshake) {
		m_clientHandshake->update(nowSeconds, [this](const uint8_t* data, size_t size) {
			m_socket->send(m_serverEndpoint, data, size);
		});
		if (m_clientHandshake->state() == ClientHandshake::State::Failed) {
			endClientSession("timeout");
		}
	}
}

void NetSession::finishHandshake(double nowSeconds) {
	if (m_clientHandshake->state() == ClientHandshake::State::Failed) {
		switch (m_clientHandshake->failure()) {
			case ClientHandshake::Failure::IdentityMismatch:
				m_pendingEnd = "server identity changed";
				break;
			case ClientHandshake::Failure::VersionMismatch:
				m_pendingEnd = "incompatible protocol version";
				break;
			case ClientHandshake::Failure::Timeout:
			case ClientHandshake::Failure::None:
				m_pendingEnd = "timeout";
				break;
		}
		return;
	}
	if (m_clientHandshake->state() != ClientHandshake::State::Established) return;
	m_serverKey = m_clientHandshake->serverKey();
	const std::string address = m_join.host + ":" + std::to_string(m_join.port);
	if (m_knownServers->find(address) != m_serverKey) {
		try {
			m_knownServers->remember(address, m_serverKey);
		} catch (const NetCryptoError&) {
			m_pendingEnd = "cannot save the server identity";
			return;
		}
	}
	const SessionKeys keys = m_clientHandshake->keys();
	addPeer(kHostPeerId, m_serverEndpoint, keys, nowSeconds);
	m_clientHandshake.reset();
	beginProof(keys);
	advanceLogin();
}

void NetSession::beginProof(const SessionKeys& keys) {
	if (m_join.identityProvider.empty()) {
		std::promise<std::vector<uint8_t>> nothing;
		nothing.set_value({});
		m_proof = nothing.get_future();
		return;
	}
	std::shared_ptr<IdentityProvider> provider = m_providers.at(m_join.identityProvider);
	if (m_join.temporaryIdentity) {
		if (!m_temporaryIdentity) m_temporaryIdentity = std::make_shared<DeviceIdentity>();
		provider = m_temporaryIdentity;
	}
	try {
		m_proof = provider->prove({keys.identityChallenge, m_serverKey});
	} catch (const std::exception& error) {
		platform::log(platform::LogLevel::Error,
				"Identity provider '" + m_join.identityProvider + "': " + error.what());
	}
	if (!m_proof.valid()) m_pendingEnd = kUnproven;
}

void NetSession::advanceLogin() {
	if (m_pendingEnd.has_value() || !ready(m_proof)) return;
	std::vector<uint8_t> proof;
	try {
		proof = m_proof.get();
		if (proof.size() > IdentityProvider::kMaxProofBytes) throw NetError("the proof is too long");
	} catch (const std::exception& error) {
		platform::log(platform::LogLevel::Error,
				"Identity provider '" + m_join.identityProvider + "': " + error.what());
		m_pendingEnd = kUnproven;
		return;
	}
	ByteWriter login = beginMessage(Envelope::Login);
	// In one piece: growing would leave a copy of the password on the heap.
	login.reserve(11 + m_join.playerName.size() + m_join.password.text().size() +
				  m_join.gameId.size() + m_join.identityProvider.size() + proof.size());
	login.str16(m_join.playerName);
	login.str16(m_join.password.text());
	login.str16(m_join.gameId);
	login.str16(m_join.identityProvider);
	login.str16({reinterpret_cast<const char*>(proof.data()), proof.size()});
	sendReliable(*m_peers.at(kHostPeerId)->connection, login);
	std::vector<uint8_t> bytes = login.take();
	wipeMemory(bytes.data(), bytes.size());
	m_join.password.clear();
}

void NetSession::pingClock(double nowSeconds) {
	if (!m_admitted || nowSeconds < m_nextClockPing) return;
	m_nextClockPing = nowSeconds + kClockPingSeconds;
	ByteWriter ping = beginMessage(Envelope::ClockPing);
	ping.u64(bitsOf(nowSeconds));
	sendUnreliable(*m_peers.at(kHostPeerId)->connection, ping);
}

void NetSession::flush(double nowSeconds) {
	if (m_role == NetRole::Offline || m_replay) return;
	if (m_role == NetRole::Client) pingClock(nowSeconds);
	for (auto& [id, peer] : m_peers) {
		if (peer->state != PeerState::Away) peer->connection->flush(nowSeconds);
	}
}

void NetSession::send(
		uint32_t peerId, NetChannel channel, const uint8_t* data, size_t size, uint32_t tag) {
	requireSendable(channel, data, size, tag);
	if (!active()) return;
	if (m_role == NetRole::Host && peerId == kHostPeerId) {
		m_localMessages.push_back({channel, std::vector<uint8_t>(data, data + size)});
		return;
	}
	transmit(peerId, static_cast<uint8_t>(Envelope::Game), channel, data, size, tag);
}

void NetSession::sendReplication(
		uint32_t peerId, NetChannel channel, const uint8_t* data, size_t size, uint32_t tag) {
	requireSendable(channel, data, size, tag);
	if (!active()) return;
	transmit(peerId, static_cast<uint8_t>(Envelope::Replication), channel, data, size,
			tag == 0 ? 0 : tag | kReplicationTag);
}

void NetSession::transmit(uint32_t peerId, uint8_t kind, NetChannel channel, const uint8_t* data,
		size_t size, uint32_t tag) {
	const auto peer = m_peers.find(peerId);
	if (m_replay || peer == m_peers.end() || peer->second->state != PeerState::Joined) return;
	ByteWriter message;
	message.reserve(size + 1);
	message.u8(kind);
	message.bytes(data, size);
	if (channel == NetChannel::Reliable) {
		sendReliable(*peer->second->connection, message);
	} else {
		peer->second->connection->sendUnreliable(message.data().data(), message.data().size(), tag);
	}
}

void NetSession::deliverLocalMessages() {
	std::vector<LocalMessage> messages;
	messages.swap(m_localMessages);
	for (const LocalMessage& message : messages) {
		if (m_pendingEnd.has_value() || !m_handler) return;
		m_handler(kHostPeerId, message.channel, message.bytes.data(), message.bytes.size());
	}
}

void NetSession::kick(uint32_t peerId, const std::string& reason) {
	if (m_role != NetRole::Host) return;
	const auto peer = m_peers.find(peerId);
	if (peer != m_peers.end() && peer->second->state != PeerState::Closing) {
		beginClosing(*peer->second, reason.empty() ? "kicked" : reason, m_now);
	}
}

void NetSession::beginClosing(Peer& peer, const std::string& reason, double nowSeconds) {
	const bool reachable = peer.state != PeerState::Away;
	announceDeparture(peer, reason);
	peer.password.clear();
	peer.state = PeerState::Closing;
	peer.deadline = nowSeconds + (reachable ? kClosingSeconds : 0.0);
	if (!reachable) return;
	ByteWriter farewell = beginMessage(Envelope::Disconnect);
	farewell.str16(reason);
	sendReliable(*peer.connection, farewell);
}

void NetSession::announceDeparture(const Peer& peer, const std::string& reason) {
	if (peer.state != PeerState::Joined && peer.state != PeerState::Away) return;
	if (m_recorder) m_recorder->left(peer.id, reason, !m_polling);
	m_roster.erase(peer.id);
	m_events.push_back({Event::Kind::PeerLeft, peer.id, reason, peer.playerId});
	ByteWriter left = beginMessage(Envelope::PeerLeft);
	left.u32(peer.id);
	left.str16(reason);
	tellOthers(peer.id, left.data());
}

void NetSession::removeDeparted(double nowSeconds) {
	if (m_replay) {
		for (auto entry = m_peers.begin(); entry != m_peers.end();) {
			const bool gone = entry->second->state == PeerState::Closing;
			entry = gone ? m_peers.erase(entry) : std::next(entry);
		}
		return;
	}
	if (m_role == NetRole::Client) {
		if (m_peers.empty()) return;
		const std::string reason = m_peers.begin()->second->connection->failureReason(nowSeconds);
		if (!reason.empty()) endClientSession(reason);
		return;
	}
	m_serverHandshake->expire(nowSeconds);
	for (auto entry = m_peers.begin(); entry != m_peers.end();) {
		Peer& peer = *entry->second;
		const bool expired = nowSeconds >= peer.deadline;
		const bool away = peer.state == PeerState::Away;
		const std::string failure = !away	  ? peer.connection->failureReason(nowSeconds)
									: expired ? "timeout"
											  : "";
		const bool closed =
				peer.state == PeerState::Closing && (expired || peer.connection->reliableIdle());
		const bool neverLoggedIn = peer.state == PeerState::AwaitingLogin && expired;
		if ((failure.empty() && !closed && !neverLoggedIn) ||
				(!failure.empty() && hold(peer, failure, nowSeconds))) {
			++entry;
			continue;
		}
		announceDeparture(peer, failure);
		releaseEndpoint(peer);
		entry = m_peers.erase(entry);
	}
}

void NetSession::sendFarewells() {
	ByteWriter farewell = beginMessage(Envelope::Disconnect);
	farewell.str16(m_role == NetRole::Host ? "server closed" : "left");
	for (auto& [id, peer] : m_peers) {
		if (peer->state == PeerState::Away) continue;
		// Nobody will be here to retransmit, so repetition stands in for reliability.
		for (int copy = 0; copy < kFarewellCopies; copy++) {
			sendUnreliable(*peer->connection, farewell);
			peer->connection->flush(m_now);
		}
	}
}

void NetSession::close() {
	if (m_role == NetRole::Offline) return;
	if (m_dispatching) {
		m_pendingEnd = "";
		return;
	}
	sendFarewells();
	reset();
}

void NetSession::_setPatient(uint32_t peerId, bool patient) {
	const auto peer = m_peers.find(peerId);
	if (peer == m_peers.end()) return;
	const float usual =
			m_role == NetRole::Host ? m_settings.timeoutSeconds : m_join.timeoutSeconds;
	peer->second->connection->setTimeout(
			patient ? std::max(usual, m_settings.loadSeconds) : usual);
}

void NetSession::_abandon(const std::string& reason) {
	if (m_role != NetRole::Client) return;
	if (m_dispatching) {
		m_pendingEnd = reason;
		return;
	}
	sendFarewells();
	endClientSession(reason);
}

void NetSession::endClientSession(const std::string& reason) {
	const uint32_t heldId = m_localPeerId;	// reset() clears it
	if (m_recorder) m_recorder->ended(reason);
	reset();
	m_events.push_back({Event::Kind::Disconnected, heldId, reason, ""});
}

void NetSession::reset() {
	m_join.password.clear();  // a join that fails early never sent it
	m_peers.clear();
	m_peerByEndpoint.clear();
	m_roster.clear();
	m_localMessages.clear();
	m_verification.reset();
	m_serverHandshake.reset();
	m_identity.reset();
	m_bans.reset();
	m_whitelist.reset();
	m_hostPlayerId.clear();
	m_clientHandshake.reset();
	m_proof = {};
	m_resolution = {};
	m_clock.reset();
	m_pendingEnd.reset();
	m_role = NetRole::Offline;
	m_localPeerId = kHostPeerId;
	m_nextPeerId = 1;
	m_joinStarted = false;
	m_admitted = false;
	m_simulationSeconds = 0.0;
	m_polled = false;
	m_recorder.reset();
	m_socket.reset();
	m_ownedSocket.reset();
}

std::optional<NetStats> NetSession::stats(uint32_t peerId) const {
	const auto peer = m_peers.find(peerId);
	if (peer == m_peers.end() || peer->second->state == PeerState::Away) return std::nullopt;
	NetStats stats = peer->second->connection->stats();
	if (m_replay) stats.rttSeconds = peer->second->recordedDelay;
	return stats;
}

size_t NetSession::unreliableBudget(uint32_t peerId, double nowSeconds) const {
	if (m_replay) return 0;
	if (m_role == NetRole::Host && peerId == kHostPeerId) return kLocalBudget;
	const auto peer = m_peers.find(peerId);
	return peer == m_peers.end() ? 0 : peer->second->connection->unreliableBudget(nowSeconds);
}

void NetSession::sortOutcomes(Peer& peer) {
	for (NetConnection::Outcome outcome : peer.connection->takeOutcomes()) {
		const bool replication = (outcome.tag & kReplicationTag) != 0;
		outcome.tag &= kMaxTag;
		(replication ? peer.replicationOutcomes : peer.gameOutcomes).push_back(outcome);
	}
}

std::vector<NetConnection::Outcome> NetSession::takeOutcomes(uint32_t peerId) {
	const auto peer = m_peers.find(peerId);
	if (peer == m_peers.end()) return {};
	sortOutcomes(*peer->second);
	return std::exchange(peer->second->gameOutcomes, {});
}

std::vector<NetConnection::Outcome> NetSession::takeReplicationOutcomes(uint32_t peerId) {
	const auto peer = m_peers.find(peerId);
	if (peer == m_peers.end()) return {};
	sortOutcomes(*peer->second);
	return std::exchange(peer->second->replicationOutcomes, {});
}

std::vector<NetSession::Event> NetSession::takeEvents() {
	std::vector<Event> taken;
	taken.swap(m_events);
	return taken;
}

NetEndpoint NetSession::localEndpoint() const {
	return m_socket == nullptr ? NetEndpoint{} : m_socket->localEndpoint();
}

std::string NetSession::serverFingerprint() const {
	return toFingerprint(m_serverKey);
}

}  // namespace bird
