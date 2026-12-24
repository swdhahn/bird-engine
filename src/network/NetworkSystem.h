#ifndef BIRD_NETWORK_NETWORKSYSTEM_H
#define BIRD_NETWORK_NETWORKSYSTEM_H

#include <memory>

#include "discovery/ServerAnnouncer.h"
#include "discovery/ServerBrowser.h"
#include "level/LevelSystem.h"
#include "replication/ReplicationSystem.h"
#include "rpc/RemoteCalls.h"
#include "session/NetSession.h"

namespace bird {

class EventBus;

/**
 * Drives one NetSession and its replication from the frame loop, and reports
 * session events on the EventBus.
 *
 * Call receive() before simulating and transmit() afterwards, in every frame:
 * a paused simulation must still answer its peers, or they time out.
 *
 * Events, queued with these payload fields:
 * - `net.connected`: `peerId`, `scene`. This client was admitted.
 * - `net.disconnected`: `reason`. An admitted client lost its session.
 * - `net.failed`: `reason`. A join ended before admission.
 * - `net.peer_joined`: `peerId`, `name`, `playerId`.
 * - `net.peer_lost`: `peerId`, `reason`. The place is held for a while.
 * - `net.peer_returned`: `peerId`, `name`.
 * - `net.peer_left`: `peerId`, `reason`, `playerId`.
 * - `net.notice`: `text`. The host addresses everybody.
 * - `net.peer_refused`: `name`, `playerId`. Not on the host's whitelist.
 *
 * LevelSystem adds the events of level changes.
 */
class NetworkSystem {
   public:
	/** @param events Receives session events; must outlive this object. */
	explicit NetworkSystem(EventBus& events);
	/** Uses an existing socket, which must outlive this object. For tests. */
	NetworkSystem(EventBus& events, NetSocket& socket);

	NetSession& session() {
		return m_session;
	}
	ReplicationSystem& replication() {
		return m_replication;
	}
	RemoteCalls& calls() {
		return m_calls;
	}
	LevelSystem& levels() {
		return m_levels;
	}

	/**
	 * Begins a search for servers, in place of an earlier one.
	 * @throws As ServerBrowser.
	 */
	void search(const ServerSearch& search) {
		m_browser = std::make_unique<ServerBrowser>(search);
	}
	/** The latest search, or null. */
	const ServerBrowser* browser() const {
		return m_browser.get();
	}

	/** Root scene for spawned objects and levels. Null before one exists. */
	void setScene(Scene* scene) {
		m_replication.setScene(scene);
		m_levels.setScene(scene);
	}

	/**
	 * Dispatches arrived messages, moves mirrored objects, queues session events, and
	 * loads levels.
	 * @param nowSeconds Monotonic time.
	 */
	void receive(double nowSeconds);

	/**
	 * Publishes simulation time and sends object changes and queued messages, at most
	 * ServerSettings::tickRate times per second.
	 * @param nowSeconds Monotonic time.
	 * @param simulationSeconds Simulated time; clients estimate the host's value.
	 */
	void transmit(double nowSeconds, double simulationSeconds);

   private:
	void publish(const NetSession::Event& event);

	EventBus& m_events;
	NetSession m_session;
	ReplicationSystem m_replication{m_session};
	RemoteCalls m_calls{m_session, m_replication};
	LevelSystem m_levels{m_session, m_replication, m_events};
	ServerAnnouncer m_announcer{m_session};
	std::unique_ptr<ServerBrowser> m_browser;
	double m_nextTransmit = 0.0;
	/** The session to which m_nextTransmit belongs. */
	uint32_t m_epoch = 0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_NETWORKSYSTEM_H
