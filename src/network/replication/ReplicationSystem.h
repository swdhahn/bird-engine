#ifndef BIRD_NETWORK_REPLICATION_REPLICATIONSYSTEM_H
#define BIRD_NETWORK_REPLICATION_REPLICATIONSYSTEM_H

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "../../util/Math.h"
#include "../session/NetSession.h"
#include "../wire/BitBuffer.h"
#include "EntityState.h"
#include "InputQueue.h"
#include "PredictedMotion.h"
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
 * simulating, except the character a player steers with a PlayerInputComponent:
 * that one is predicted. The transform and the fields of the prefab's root object are
 * replicated; children of a prefab scene are created but not updated.
 */
class ReplicationSystem {
   public:
	/** Engine-internal: lets remote calls keep their order with spawns and despawns. */
	class CallPort {
	   public:
		virtual ~CallPort() = default;
		/** Handles a call. @return Why the link to the peer must end, or empty. */
		virtual std::string receiveCall(uint32_t peerId, const uint8_t* data, size_t size) = 0;
		/** Host: the object still exists on the clients. */
		virtual void beforeDespawn(uint32_t netId) = 0;
	};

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

	/**
	 * Applies player input to the objects it steers. Call at the start of every
	 * fixed step, before scripts and physics.
	 */
	void beforeStep(float fixedDelta);
	/** Records predicted motion. Call after the physics of every fixed step. */
	void afterStep();

	/** Predictions this machine has had to correct so far. */
	uint64_t correctionCount() const {
		return m_corrections;
	}

	/** Moves mirrored objects to their displayed pose. Call after NetSession::poll(). */
	void present();

	/**
	 * Host: queues spawns, despawns, and changes for every client, in
	 * O(clients * objects). Client: queues the local player's input. Call once
	 * per network tick, before NetSession::flush().
	 * @param nowSeconds Monotonic time.
	 * @param tickSeconds Simulated time at which the current state was reached.
	 */
	void replicate(double nowSeconds, double tickSeconds);

	/** Engine-internal: receives remote calls; null detaches. */
	void _setCallPort(CallPort* port) {
		m_callPort = port;
	}
	/** Engine-internal: sends a remote call to a peer. */
	void _sendCall(uint32_t peerId, NetChannel channel, const uint8_t* data, size_t size);
	/** Engine-internal: true for the id of any object ever spawned here. */
	bool _wasSpawned(uint32_t netId) const {
		return netId != 0 && netId < m_nextNetId;
	}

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
		/** Input of a remote owner. */
		InputQueue inputs;
		/** What the owner was last told: sequence taken and steps starved since. */
		std::pair<uint32_t, uint32_t> reported{0, 0};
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
		/** Present when the local player steers the object. */
		std::unique_ptr<PredictedMotion> prediction;
		/** Tick of the newest host result compared with the prediction. */
		uint32_t confirmedTick = 0;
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

	void steerHosted(uint32_t netId, Hosted& entity, float fixedDelta);
	void steerMirrored(Mirrored& entity, float fixedDelta);
	void sendInputs();
	/** Tells an owner how far its input was simulated, and with what result. */
	void sendResult(uint32_t peerId, uint32_t netId, Hosted& entity);
	bool receiveInputs(uint32_t peerId, const uint8_t* data, size_t size);
	bool receiveResult(const uint8_t* data, size_t size);

	/** Handles a message. @return Why the link to the peer must end, or empty. */
	std::string receive(uint32_t peerId, const uint8_t* data, size_t size);
	std::string receiveFromHost(const uint8_t* data, size_t size);
	std::string receiveSpawn(const uint8_t* data, size_t size);
	bool receiveDespawn(const uint8_t* data, size_t size);
	bool receiveUpdates(const uint8_t* data, size_t size);
	bool applyUpdate(Mirrored& entity, BitReader& reader, uint32_t tick, double tickSeconds);

	NetSession& m_session;
	CallPort* m_callPort = nullptr;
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

	// Both
	/** Objects with a NetworkInputComponent. */
	std::vector<uint32_t> m_steered;
	float m_fixedDelta = 0.0f;
	uint64_t m_corrections = 0;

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
