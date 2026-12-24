#include "NetServer.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "NetProtocol.h"
#include "SocketTransport.h"

namespace bird {
namespace {

bool secretsMatch(std::string_view left, std::string_view right) {
	const size_t length = std::max(left.size(), right.size());
	unsigned difference = left.size() == right.size() ? 0u : 1u;
	for (size_t index = 0; index < length; index++) {
		const unsigned a = index < left.size() ? static_cast<unsigned char>(left[index]) : 0u;
		const unsigned b = index < right.size() ? static_cast<unsigned char>(right[index]) : 0u;
		difference |= a ^ b;
	}
	return difference == 0u;
}

NetToken makeToken() {
	NetToken token{};
	try {
		std::random_device device;
		std::uniform_int_distribution<int> distribution(0, 255);
		for (uint8_t& byte : token) byte = static_cast<uint8_t>(distribution(device));
	} catch (const std::exception&) {
		std::mt19937 generator(0xB17Du);
		std::uniform_int_distribution<int> distribution(0, 255);
		for (uint8_t& byte : token) byte = static_cast<uint8_t>(distribution(generator));
	}
	const bool any = std::any_of(token.begin(), token.end(), [](uint8_t byte) { return byte != 0; });
	if (!any) token[0] = 1;
	return token;
}

}  // namespace

NetServer::NetServer()
	: m_owned(std::make_unique<SocketTransport>()), m_transport(m_owned.get()) {}

NetServer::NetServer(NetTransport& transport) : m_transport(&transport) {}

NetServer::~NetServer() { close(); }

void NetServer::host(const ServerSettings& settings) {
	if (m_role != NetRole::Offline) throw std::logic_error("NetServer: session already open");
	if (!(settings.tickRate > 0.0f)) {
		throw std::invalid_argument("NetServer: tickRate must be positive");
	}
	if (m_owned) m_owned->listen(settings.bindAddress, settings.port);
	m_settings = settings;
	if (m_owned) m_settings.port = m_owned->boundTcpPort();
	m_scenePath = settings.scene;
	m_role = NetRole::Host;
	m_localPeerId = 0;
	m_clockStarted = false;
	m_serverTick = 0;
}

void NetServer::connect(const std::string& host, uint16_t port, const std::string& playerName,
						const std::string& password) {
	if (m_role != NetRole::Offline) throw std::logic_error("NetServer: session already open");
	if (port == 0) throw std::invalid_argument("NetServer: port must be non-zero");
	if (host.empty()) throw std::invalid_argument("NetServer: host is empty");
	m_remote.host = host;
	m_remote.port = port;
	m_playerName = playerName;
	m_password = password;
	m_role = NetRole::Client;
	m_helloSent = false;
	m_localPeerId = 0;
	if (m_owned) m_owned->connect(host, port);
}

void NetServer::poll(double nowSeconds) {
	if (m_role == NetRole::Offline || m_transport == nullptr) return;
	if (!std::isfinite(nowSeconds)) {
		throw std::invalid_argument("NetServer: clock is non-finite");
	}
	advanceClock(nowSeconds);
	m_transport->poll();

	std::vector<PeerEvent> disconnects;
	for (const PeerEvent& event : m_transport->takePeerEvents()) {
		if (event.kind == PeerEvent::Kind::Disconnected) {
			disconnects.push_back(event);
		} else {
			handlePeerEvent(event, nowSeconds);
		}
	}

	for (const InboundTcp& chunk : m_transport->takeTcp()) {
		Peer* peer = findPeer(chunk.peerId);
		if (peer == nullptr && m_role == NetRole::Client && chunk.peerId == m_transportPeer) {
			// Client frames arrive on the server link before a local peer record exists.
		}
		if (m_role == NetRole::Client) {
			m_clientFramer.push(chunk.bytes.data(), chunk.bytes.size());
			TcpFrame frame;
			while (m_clientFramer.next(frame)) {
				Peer standIn;
				standIn.id = m_transportPeer;
				handleFrame(standIn, frame, nowSeconds);
				if (m_role == NetRole::Offline) return;
			}
			continue;
		}
		if (peer == nullptr) continue;
		peer->framer.push(chunk.bytes.data(), chunk.bytes.size());
		peer->lastHeard = nowSeconds;
		TcpFrame frame;
		while (peer->framer.next(frame)) {
			const uint32_t id = peer->id;
			handleFrame(*peer, frame, nowSeconds);
			if (m_role == NetRole::Offline) return;
			peer = findPeer(id);
			if (peer == nullptr) break;
		}
	}
	for (const InboundUdp& datagram : m_transport->takeUdp()) {
		handleDatagram(datagram, nowSeconds);
		if (m_role == NetRole::Offline) return;
	}
	for (const PeerEvent& event : disconnects) {
		if (m_role == NetRole::Offline) break;
		handlePeerEvent(event, nowSeconds);
	}
	if (m_role == NetRole::Offline) return;

	std::vector<uint32_t> stale;
	for (const Peer& peer : m_peers) {
		if (nowSeconds - peer.lastHeard > static_cast<double>(m_settings.timeoutSeconds)) {
			stale.push_back(peer.id);
		}
	}
	for (uint32_t peerId : stale) dropPeer(peerId, "timeout", true);

	if (m_role == NetRole::Client && m_localPeerId != 0) sendPing(nowSeconds);
}

void NetServer::close() {
	m_peers.clear();
	m_role = NetRole::Offline;
	m_helloSent = false;
	m_localPeerId = 0;
	m_transportPeer = 0;
	m_clientFramer.reset();
	if (m_transport != nullptr) {
		NetTransport* transport = m_transport;
		if (m_owned) m_transport = nullptr;
		transport->close();
		if (m_owned) m_transport = m_owned.get();
	}
}

void NetServer::advanceClock(double nowSeconds) {
	if (!isServer() || !(m_settings.tickRate > 0.0f)) return;
	const double step = 1.0 / static_cast<double>(m_settings.tickRate);
	if (!m_clockStarted) {
		m_clockStarted = true;
		m_nextTickTime = nowSeconds + step;
		return;
	}
	int steps = 0;
	while (nowSeconds + 1.0e-9 >= m_nextTickTime && steps < 8) {
		m_serverTick++;
		m_nextTickTime += step;
		steps++;
	}
	if (steps == 8 && nowSeconds > m_nextTickTime) m_nextTickTime = nowSeconds + step;
}

void NetServer::handlePeerEvent(const PeerEvent& event, double nowSeconds) {
	if (event.kind == PeerEvent::Kind::Disconnected) {
		if (m_role == NetRole::Client && m_localPeerId == 0) {
			notice(Notice::Kind::Failed, 0, "connection closed");
			m_role = NetRole::Offline;
			return;
		}
		const Peer* peer = findPeer(event.peerId);
		const bool welcomed = peer != nullptr && peer->welcomed;
		m_peers.erase(std::remove_if(m_peers.begin(), m_peers.end(),
									 [&](const Peer& item) { return item.id == event.peerId; }),
					  m_peers.end());
		if (welcomed) notice(Notice::Kind::PeerLeft, event.peerId, "");
		return;
	}
	if (m_role == NetRole::Host &&
		(event.kind == PeerEvent::Kind::Accepted || event.kind == PeerEvent::Kind::Connected)) {
		if (findPeer(event.peerId) != nullptr) return;
		Peer peer;
		peer.id = event.peerId;
		peer.address = event.address;
		peer.lastHeard = nowSeconds;
		m_peers.push_back(std::move(peer));
		return;
	}
	if (m_role == NetRole::Client && event.kind == PeerEvent::Kind::Connected && !m_helloSent) {
		m_transportPeer = event.peerId;
		const std::vector<uint8_t> body = encodeHelloBody(HelloMessage{m_playerName, m_password});
		sendFrame(event.peerId, TcpMessageType::Hello, body);
		m_helloSent = true;
	}
}

void NetServer::handleFrame(Peer& peer, const TcpFrame& frame, double nowSeconds) {
	if (m_role == NetRole::Host && frame.type == TcpMessageType::Hello) {
		HelloMessage hello;
		if (!decodeHelloBody(frame.body.data(), frame.body.size(), hello)) {
			notice(Notice::Kind::Failed, peer.id, "bad hello");
			dropPeer(peer.id, "bad hello", true);
			return;
		}
		acceptHello(peer, hello, nowSeconds);
		return;
	}
	if (m_role == NetRole::Client && frame.type == TcpMessageType::Welcome) {
		WelcomeMessage welcome;
		if (!decodeWelcomeBody(frame.body.data(), frame.body.size(), welcome)) {
			notice(Notice::Kind::Failed, 0, "bad welcome");
			m_role = NetRole::Offline;
			return;
		}
		m_localPeerId = welcome.peerId;
		m_token = welcome.token;
		m_serverTick = welcome.serverTick;
		m_scenePath = welcome.scenePath;
		m_settings.interpolationDelay = welcome.interpolationDelay;
		notice(Notice::Kind::Welcomed, welcome.peerId, welcome.scenePath);
		sendPing(nowSeconds);
		return;
	}
	if (m_role == NetRole::Client && frame.type == TcpMessageType::Disconnect) {
		std::string reason = "disconnected";
		std::string decoded;
		if (decodeDisconnectBody(frame.body.data(), frame.body.size(), decoded) && !decoded.empty()) {
			reason = decoded;
		}
		notice(Notice::Kind::Failed, m_localPeerId, reason);
		m_role = NetRole::Offline;
	}
}

void NetServer::acceptHello(Peer& peer, const HelloMessage& hello, double nowSeconds) {
	peer.lastHeard = nowSeconds;
	if (peer.welcomed) return;
	if (!secretsMatch(m_settings.password, hello.password)) {
		notice(Notice::Kind::Failed, peer.id, "password");
		dropPeer(peer.id, "password", true);
		return;
	}
	size_t welcomed = 0;
	for (const Peer& item : m_peers) {
		if (item.welcomed) welcomed++;
	}
	if (welcomed >= m_settings.maxPlayers) {
		notice(Notice::Kind::Failed, peer.id, "full");
		dropPeer(peer.id, "full", true);
		return;
	}
	peer.welcomed = true;
	peer.name = hello.playerName;
	peer.token = makeToken();
	WelcomeMessage welcome;
	welcome.peerId = peer.id;
	welcome.token = peer.token;
	welcome.serverTick = m_serverTick;
	welcome.interpolationDelay = m_settings.interpolationDelay;
	welcome.scenePath = m_settings.scene;
	const std::vector<uint8_t> body = encodeWelcomeBody(welcome);
	sendFrame(peer.id, TcpMessageType::Welcome, body);
	notice(Notice::Kind::PeerJoined, peer.id, hello.playerName);
}

void NetServer::handleDatagram(const InboundUdp& datagram, double nowSeconds) {
	if (m_role == NetRole::Host) {
		PingPacket ping;
		if (!decodePingPacket(datagram.bytes.data(), datagram.bytes.size(), ping)) return;
		Peer* peer = findByToken(ping.token);
		if (peer == nullptr) return;
		peer->address = datagram.from;
		peer->lastHeard = nowSeconds;
		PingPacket pong = ping;
		pong.tick = m_serverTick;
		const std::vector<uint8_t> bytes = encodePongPacket(pong);
		m_transport->sendUdp(peer->address, bytes.data(), bytes.size());
		return;
	}
	if (m_role == NetRole::Client) {
		PingPacket pong;
		if (!decodePongPacket(datagram.bytes.data(), datagram.bytes.size(), pong)) return;
		if (pong.token != m_token) return;
		m_serverTick = pong.tick;
		if (m_pingSentAt >= 0.0) {
			const float sample = static_cast<float>(std::max(0.0, nowSeconds - m_pingSentAt));
			m_smoothedRtt = m_smoothedRtt == 0.0f ? sample : (0.875f * m_smoothedRtt + 0.125f * sample);
		}
	}
}

void NetServer::dropPeer(uint32_t peerId, const std::string& reason, bool tellPeer) {
	Peer* peer = findPeer(peerId);
	if (peer == nullptr) return;
	const bool welcomed = peer->welcomed;
	if (tellPeer) {
		const std::vector<uint8_t> body = encodeDisconnectBody(reason);
		try {
			sendFrame(peerId, TcpMessageType::Disconnect, body);
		} catch (const std::exception&) {
		}
	}
	m_peers.erase(std::remove_if(m_peers.begin(), m_peers.end(),
								 [&](const Peer& item) { return item.id == peerId; }),
				  m_peers.end());
	if (m_transport != nullptr) m_transport->disconnectPeer(peerId);
	if (welcomed) notice(Notice::Kind::PeerLeft, peerId, reason);
}

void NetServer::sendFrame(uint32_t peerId, TcpMessageType type, const std::vector<uint8_t>& body) {
	const uint8_t* data = body.empty() ? nullptr : body.data();
	const std::vector<uint8_t> frame = encodeTcpFrame(type, data, body.size());
	m_transport->sendTcp(peerId, frame.data(), frame.size());
}

void NetServer::sendPing(double nowSeconds) {
	if (m_role != NetRole::Client || m_localPeerId == 0 || m_transport == nullptr) return;
	if (m_lastPingTime >= 0.0 && nowSeconds - m_lastPingTime < 0.5) return;
	PingPacket ping;
	ping.sequence = ++m_pingSequence;
	ping.tick = m_serverTick;
	ping.token = m_token;
	const std::vector<uint8_t> bytes = encodePingPacket(ping);
	m_transport->sendUdp(m_remote, bytes.data(), bytes.size());
	m_lastPingTime = nowSeconds;
	m_pingSentAt = nowSeconds;
}

NetServer::Peer* NetServer::findPeer(uint32_t peerId) {
	for (Peer& peer : m_peers) {
		if (peer.id == peerId) return &peer;
	}
	return nullptr;
}

NetServer::Peer* NetServer::findByToken(const NetToken& token) {
	for (Peer& peer : m_peers) {
		if (peer.welcomed && peer.token == token) return &peer;
	}
	return nullptr;
}

void NetServer::notice(Notice::Kind kind, uint32_t peerId, const std::string& text) {
	Notice item;
	item.kind = kind;
	item.peerId = peerId;
	item.text = text;
	m_notices.push_back(std::move(item));
}

std::vector<uint32_t> NetServer::peers() const {
	std::vector<uint32_t> ids;
	if (m_role == NetRole::Client) {
		if (m_localPeerId != 0) ids.push_back(m_localPeerId);
		return ids;
	}
	for (const Peer& peer : m_peers) {
		if (peer.welcomed) ids.push_back(peer.id);
	}
	return ids;
}

std::vector<NetServer::Notice> NetServer::takeNotices() {
	std::vector<Notice> taken;
	taken.swap(m_notices);
	return taken;
}

}  // namespace bird
