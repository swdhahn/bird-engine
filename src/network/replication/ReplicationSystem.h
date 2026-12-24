#ifndef BIRD_NETWORK_REPLICATION_REPLICATIONSYSTEM_H
#define BIRD_NETWORK_REPLICATION_REPLICATIONSYSTEM_H

#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "../../util/Math.h"
#include "../session/NetSession.h"
#include "../wire/BitBuffer.h"
#include "EntityState.h"
#include "SnapshotInterpolator.h"

namespace bird {

class NetworkIdentityComponent;
class Scene;

/**
 * Mirrors the host's spawned prefabs on every client.
 *
 * The host sends each object's prefab name and full state once, reliably, then
 * only the values that changed since the state that client is known to hold.
 * A lost datagram needs no retransmission: the next one carries whatever is
 * still unacknowledged. Clients display objects ServerSettings::interpolationDelay
 * behind the newest state that can have arrived, which hides jitter and single
 * losses.
 *
 * Every machine must register the same prefabs with the PrefabManager before
 * joining; a client never loads a file because a server named one. Physics
 * bodies and characters of mirrored objects follow the host instead of
 * simulating. The transform and the fields of the prefab's root object are
 * replicated; children of a prefab scene are created but not updated.
 */
class ReplicationSystem {
   public:
	/** @param session Must outlive this object, which takes its replication messages. */
	explicit ReplicationSystem(NetSession& session);
	~ReplicationSystem();

	ReplicationSystem(const ReplicationSystem&) = delete;
	ReplicationSystem& operator=(const ReplicationSystem&) = delete;

	/** Scene that receives spawned objects. Null before one exists. */
	void setScene(Scene* scene) {
		m_scene = scene;
	}

	/**
	 * Creates a prefab here and on every client, present and future.
	 * Also valid offline; clients then receive the object once hosting starts.
	 * @param ownerPeerId Player whose departure despawns the object.
	 * @return The new object.
	 * @throws std::logic_error on a client, or without a scene.
	 * @throws std::invalid_argument when the prefab does not exist or the
	 *         position is non-finite.
	 * @throws std::length_error when its replicated fields exceed one datagram.
	 */
	WorldObject* spawn(const std::string& prefab, const WorldVector3& position,
			const Quaternion& rotation = Quaternion(1.0f, 0.0f, 0.0f, 0.0f),
			uint32_t ownerPeerId = kHostPeerId);

	/**
	 * Removes a spawned object everywhere. Equivalent to removing it from its scene.
	 * @throws std::logic_error on a client.
	 * @throws std::invalid_argument when the object was not spawned here.
	 */
	void despawn(WorldObject* object);

	/** The live object with this id, or null. O(log n). */
	WorldObject* find(uint32_t netId) const;

	/** Replicated objects alive on this machine. */
	size_t count() const {
		return m_hosted.size() + m_mirrored.size();
	}

	/** Moves mirrored objects to their displayed pose. Call after NetSession::poll(). */
	void present();

	/**
	 * Host: queues spawns, despawns, and changes for every client. Call once
	 * per network tick, before NetSession::flush(). O(clients * objects).
	 * @param nowSeconds Monotonic time.
	 * @param tickSeconds Simulated time at which the current state was reached.
	 */
	void replicate(double nowSeconds, double tickSeconds);

	/** Engine-internal: an object's identity left its scene. */
	void _forget(uint32_t netId, const NetworkIdentityComponent& identity);

   private:
	/** An object simulated here. */
	struct Hosted {
		Hosted(WorldObject& object, std::string prefabName, uint32_t owner)
			: state(object), prefab(std::move(prefabName)), ownerPeerId(owner) {}
		EntityState state;
		std::string prefab;
		uint32_t ownerPeerId;
		NetworkIdentityComponent* identity = nullptr;
		std::vector<uint32_t> words;
		/** Tick at which each word last changed. */
		std::vector<uint32_t> changedAt;
		uint32_t lastChange = 0;
		/** Latest tick at which the transform did not change. */
		uint32_t restedAt = 0;
	};
	/** What one client knows about one object. */
	struct View {
		/** Tick whose state the client certainly holds. */
		uint32_t acknowledged = 0;
		/** Tick whose state is acknowledged or still under way. */
		uint32_t sent = 0;
		float priority = 0.0f;
	};
	struct Datagram {
		uint32_t tick = 0;
		std::vector<uint32_t> netIds;
	};
	struct Client {
		std::unordered_map<uint32_t, View> views;
		std::unordered_map<uint32_t, Datagram> inFlight;  // by tag
	};
	/** An object simulated by the host and displayed here. */
	struct Mirrored {
		explicit Mirrored(WorldObject& object) : state(object) {}
		EntityState state;
		NetworkIdentityComponent* identity = nullptr;
		std::vector<uint32_t> words;
		uint32_t tick = 0;
		SnapshotInterpolator motion;
	};
	/** An update that overtook its object's spawn. */
	struct EarlyUpdate {
		uint32_t tick = 0;
		double tickSeconds = 0.0;
		size_t bitCount = 0;
		std::vector<uint8_t> bytes;
	};

	/**
	 * Discards what belongs to a session that is over, and on a joined client
	 * also what it spawned offline: the host's world replaces its own.
	 */
	void followSession();
	void dropMirrored();
	void dropHosted();

	void updateClients();
	void settleDatagrams(uint32_t peerId, Client& client);
	void captureAll();
	void announce(uint32_t peerId, Client& client);
	void sendUpdates(uint32_t peerId, Client& client, double nowSeconds);
	bool writeUpdate(BitWriter& writer, uint32_t netId, const Hosted& entity, const View& view);

	/** Handles a message from the host. @return Why the session must end, or empty. */
	std::string receive(const uint8_t* data, size_t size);
	std::string receiveSpawn(const uint8_t* data, size_t size);
	bool receiveDespawn(const uint8_t* data, size_t size);
	bool receiveUpdates(const uint8_t* data, size_t size);
	bool applyUpdate(Mirrored& entity, BitReader& reader, uint32_t tick, double tickSeconds);

	NetSession& m_session;
	Scene* m_scene = nullptr;
	uint32_t m_sessionEpoch = 0;

	// Host
	std::map<uint32_t, Hosted> m_hosted;
	std::map<uint32_t, Client> m_clients;
	uint32_t m_nextNetId = 1;
	uint32_t m_nextTag = 1;
	uint32_t m_tick = 0;
	double m_tickSeconds = 0.0;
	std::vector<uint32_t> m_scratch;

	// Client
	std::map<uint32_t, Mirrored> m_mirrored;
	std::unordered_map<uint32_t, std::vector<EarlyUpdate>> m_early;
	size_t m_earlyCount = 0;
	uint32_t m_newestNetId = 0;
	double m_serverSeconds = 0.0;
	/** Host time whose state is on display. */
	double m_shownSeconds = 0.0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_REPLICATION_REPLICATIONSYSTEM_H
