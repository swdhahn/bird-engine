#include "NetworkSystem.h"

#include <utility>

#include "../events/EventBus.h"

namespace bird {

NetworkSystem::NetworkSystem(EventBus& events) : m_events(events) {}

NetworkSystem::NetworkSystem(EventBus& events, NetSocket& socket)
	: m_events(events), m_session(socket) {}

void NetworkSystem::receive(double nowSeconds) {
	m_session.poll(nowSeconds);
	m_replication.present();
	for (const NetSession::Event& event : m_session.takeEvents()) publish(event);
	m_levels.update(nowSeconds);
	m_announcer.update(nowSeconds);
	if (m_browser) m_browser->update(nowSeconds);
}

void NetworkSystem::transmit(double nowSeconds, double simulationSeconds) {
	m_session.setSimulationSeconds(simulationSeconds);
	if (m_epoch != m_session.epoch()) {
		m_epoch = m_session.epoch();
		m_nextTransmit = 0.0;  // the schedule of another session, at another rate
	}
	if (nowSeconds < m_nextTransmit) return;
	const double interval = 1.0 / m_session.settings().tickRate;
	// Advancing from the schedule keeps the average rate exact; after a stall,
	// missed transmissions are skipped instead of sent in a burst.
	m_nextTransmit += interval;
	if (m_nextTransmit < nowSeconds) m_nextTransmit = nowSeconds + interval;
	m_replication.replicate(nowSeconds, simulationSeconds);
	m_calls.flush();  // after the spawns that calls may refer to
	m_session.flush(nowSeconds);
}

void NetworkSystem::publish(const NetSession::Event& event) {
	using Kind = NetSession::Event::Kind;
	EventPayload payload;
	const auto peerId = static_cast<int64_t>(event.peerId);
	switch (event.kind) {
		case Kind::Connected:
			payload.set("peerId", peerId).set("scene", event.text);
			m_events.emit("net.connected", std::move(payload));
			return;
		case Kind::Disconnected:
			payload.set("reason", event.text);
			m_events.emit(event.peerId == kHostPeerId ? "net.failed" : "net.disconnected",
					std::move(payload));
			return;
		case Kind::PeerJoined:
			payload.set("peerId", peerId).set("name", event.text).set("playerId", event.playerId);
			m_events.emit("net.peer_joined", std::move(payload));
			return;
		case Kind::PeerLeft:
			payload.set("peerId", peerId).set("reason", event.text).set("playerId", event.playerId);
			m_events.emit("net.peer_left", std::move(payload));
			return;
		case Kind::PeerLost:
			payload.set("peerId", peerId).set("reason", event.text);
			m_events.emit("net.peer_lost", std::move(payload));
			return;
		case Kind::PeerReturned:
			payload.set("peerId", peerId).set("name", event.text);
			m_events.emit("net.peer_returned", std::move(payload));
			return;
		case Kind::Notice:
			payload.set("text", event.text);
			m_events.emit("net.notice", std::move(payload));
			return;
		case Kind::PeerRefused:
			payload.set("name", event.text).set("playerId", event.playerId);
			m_events.emit("net.peer_refused", std::move(payload));
			return;
	}
}

}  // namespace bird
