#ifndef BIRD_NETWORK_REPLICATION_REPLICATIONSYSTEM_H
#define BIRD_NETWORK_REPLICATION_REPLICATIONSYSTEM_H

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "../../util/Math.h"
#include "../session/NetSession.h"
#include "../wire/BitBuffer.h"
#include "EntityState.h"
#include "InputQueue.h"
#include "InterestGrid.h"
#include "PredictedMotion.h"
#include "SnapshotInterpolator.h"

namespace bird {

class Component;
class NetworkIdentityComponent;
class Scene;

/** Work done by a host so far, for statistics. */
struct ReplicationTotals {
	uint64_t updates = 0;
	uint64_t datagrams = 0;
};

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
 * With a view distance, a client receives only what lies near its player. The
 * rest does not exist on that machine, so no modified client can reveal it.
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

	/** Engine-internal: handles a level message. @return Why the link must end, or empty. */
	using LevelHandler =
			std::function<std::string(uint32_t peerId, const uint8_t* data, size_t size)>;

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

	/**
	 * Host or offline: whether an object survives a change of level, everywhere.
	 * @throws std::invalid_argument when the object was not spawned here.
	 */
	void setPersistent(WorldObject* object, bool persistent);

	/**
	 * Host: how near a player must be to receive an object, instead of
	 * ServerSettings::viewDistance. The owner always receives it.
	 * @param metres 0 shows the object to everyone, wherever they are.
	 * @throws std::invalid_argument when the object was not spawned here, or
	 *         `metres` is negative or non-finite.
	 */
	void setViewDistance(WorldObject* object, float metres);

	/**
	 * Host: where a player looks from, such as a spectator's camera. Without
	 * a viewpoint, players look from every object they own; a player who owns
	 * none receives only objects without a view distance.
	 * @param position Empty returns to the owned objects.
	 * @throws std::invalid_argument when the position is non-finite.
	 */
	void setViewpoint(uint32_t peerId, const std::optional<WorldVector3>& position);

	/**
	 * Host: runs `query` while bodies and characters stand where this player
	 * saw them, so that a shot hits what the player aimed at despite the delay.
	 *
	 * Moves only what raycasts, shape casts, and overlaps test, and neither the
	 * player's own objects nor the transforms of any object. Goes back at most
	 * ServerSettings::maxRewind, and never far from the delay measured for the
	 * link, whatever the client claims. For the host's own player, or without a
	 * session, runs `query` unchanged.
	 * @throws std::logic_error when called from within `query` or a physics step.
	 */
	template <typename Query>
	void rewind(uint32_t peerId, Query query) {
		struct Scope {
			ReplicationSystem& system;
			~Scope() {
				system.endRewind();
			}
		};
		beginRewind(peerId);
		const Scope scope{*this};
		query();
	}
	/** Prefer rewind(). Every beginRewind() that returns needs one endRewind(). */
	void beginRewind(uint32_t peerId);
	void endRewind();

	/** Host: simulated time a player saw while acting, for rewind(). */
	double viewSeconds(uint32_t peerId) const;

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

	const ReplicationTotals& totals() const {
		return m_totals;
	}
	/** Host: objects a player currently receives. */
	size_t visibleCount(uint32_t peerId) const;

	/** Moves mirrored objects to their displayed pose. Call after NetSession::poll(). */
	void present();

	/**
	 * Host: queues spawns, despawns, and changes for every client, in
	 * O(objects log objects + clients * visible objects). Client: queues the
	 * local player's input. Call once per network tick, before NetSession::flush().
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
	/** Engine-internal: true when the object exists on a client's machine. */
	bool _knows(uint32_t peerId, uint32_t netId) const;
	/** Engine-internal: true for the id of any object ever spawned here. */
	bool _wasSpawned(uint32_t netId) const {
		return netId != 0 && netId < m_nextNetId;
	}

	/** Engine-internal: `accepts` tells whether a client is ready for objects. */
	void _setLevelPort(LevelHandler handler, std::function<bool(uint32_t)> accepts);
	/** Engine-internal: sends a level message to a peer, in order with spawns. */
	void _sendLevel(uint32_t peerId, const uint8_t* data, size_t size);
	/** Engine-internal: removes the objects of the level from one client. */
	void _concealLevel(uint32_t peerId);
	/** Engine-internal: despawns every object that is not persistent. */
	void _clearLevel();

	/** Engine-internal: see NetworkIdentityComponent::_shownSeconds(). */
	std::optional<double> _shownSeconds(uint32_t netId) const;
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
		/** Newest input the owner sent, sampled at Client::viewSeconds. */
		uint32_t newestInput = 0;
		/** Replaces ServerSettings::viewDistance. */
		std::optional<float> viewDistance;
		bool persistent = false;
		WorldVector3 position{0.0};
		/** Poses as clients display them, for rewind(). */
		SnapshotInterpolator past;
	};
	/** What one client knows about one object. */
	struct View {
		const Hosted* entity = nullptr;
		/** Latest tick at which the object was in view. */
		uint32_t shownAt = 0;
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
		/** NetSession::linkNumber() to which everything below applies; 0 for none. */
		uint32_t link = 0;
		std::unordered_map<uint32_t, View> views;
		std::unordered_map<uint32_t, Datagram> inFlight;  // by tag
		/** Spawns and despawns sent so far. */
		uint32_t structure = 0;
		/** Simulated time on the player's display, as last reported. */
		std::optional<double> viewSeconds;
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
	/** A datagram of updates that overtook a spawn or despawn. */
	struct EarlyUpdates {
		uint32_t structure = 0;
		std::vector<uint8_t> bytes;
	};
	struct Located {
		uint32_t netId = 0;
		const Hosted* entity = nullptr;
	};
	/** A body or character that rewind() moved, and where it belongs. */
	struct Displaced {
		uint32_t netId = 0;
		const Component* collider = nullptr;
		WorldVector3 position{0.0};
		Quaternion rotation{1.0f, 0.0f, 0.0f, 0.0f};
	};

	/**
	 * Discards what belongs to a session that is over, and on a joined client
	 * also what it spawned offline: the host's world replaces its own.
	 */
	void followSession();
	void dropMirrored();
	void dropHosted();

	/** True when the client has loaded the level its objects belong to. */
	bool accepts(uint32_t peerId) const {
		return !m_accepts || m_accepts(peerId);
	}
	void updateClients();
	void settleDatagrams(uint32_t peerId, Client& client);
	void captureAll();
	/** Sorts hosted objects by who can see them. */
	void locateObjects();
	/** Spawns what came into a client's view, and despawns what left it. */
	void updateViews(uint32_t peerId, Client& client);
	void announce(uint32_t peerId, Client& client, uint32_t netId, const Hosted& entity);
	/** Removes an object from a client that has it. */
	void conceal(uint32_t peerId, Client& client, uint32_t netId);
	void removeHosted(const std::vector<uint32_t>& netIds);
	Hosted& hostedEntry(const WorldObject* object);
	void sendUpdates(uint32_t peerId, Client& client, double nowSeconds);
	bool writeUpdate(BitWriter& writer, uint32_t netId, const Hosted& entity, const View& view);

	void steerHosted(uint32_t netId, Hosted& entity, float fixedDelta);
	void steerMirrored(uint32_t netId, Mirrored& entity, float fixedDelta);
	/** The local player's input for this step, live or recorded; empty when there is none. */
	std::optional<NetInput> sampleLocal(uint32_t netId, NetworkInputSource& source);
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
	/** Counts a spawn or despawn, and applies the updates that waited for it. */
	bool advanceStructure();
	bool applyUpdate(Mirrored& entity, BitReader& reader, uint32_t tick, double tickSeconds);

	NetSession& m_session;
	CallPort* m_callPort = nullptr;
	LevelHandler m_levelHandler;
	std::function<bool(uint32_t)> m_accepts;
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
	std::map<uint32_t, WorldVector3> m_viewpoints;
	ReplicationTotals m_totals;
	/** Rebuilt every tick; members only to reuse their memory. */
	std::vector<Located> m_everywhere;
	std::vector<Located> m_nearby;
	std::vector<WorldVector3> m_nearbyPositions;
	std::map<uint32_t, std::vector<Located>> m_owned;
	std::vector<Located> m_entering;
	std::vector<uint32_t> m_leaving;
	InterestGrid m_grid;
	/** The object whose input is being simulated, or null. */
	const Hosted* m_steering = nullptr;
	std::vector<Displaced> m_displaced;
	bool m_rewinding = false;

	// Both
	/** Objects with a NetworkInputSource. */
	std::vector<uint32_t> m_steered;
	float m_fixedDelta = 0.0f;
	uint64_t m_corrections = 0;

	// Client
	std::map<uint32_t, Mirrored> m_mirrored;
	std::vector<EarlyUpdates> m_early;
	/** Spawns and despawns received so far. */
	uint32_t m_structure = 0;
	double m_serverSeconds = 0.0;
	/** Host time whose state is on display. */
	double m_shownSeconds = 0.0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_REPLICATION_REPLICATIONSYSTEM_H
