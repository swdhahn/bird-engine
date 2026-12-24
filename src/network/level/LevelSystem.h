#ifndef BIRD_NETWORK_LEVEL_LEVELSYSTEM_H
#define BIRD_NETWORK_LEVEL_LEVELSYSTEM_H

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>

#include "../../util/Memory.hpp"
#include "../replication/ReplicationSystem.h"
#include "../session/NetSession.h"

namespace bird {

class EventBus;
class Scene;

/**
 * Moves every player of a session from one level to the next.
 *
 * A level is a scene below the root scene. Changing it removes the previous
 * level and every spawned object, except those marked with
 * ReplicationSystem::setPersistent(). The host sends each client the name of
 * the level only: every machine must register the same levels, and never loads
 * a file because a server named one. A client receives spawned objects once
 * both sides have loaded. Also works offline.
 *
 * A hosted session begins in the level that ServerSettings::scene names, when
 * that level is registered.
 *
 * Events, queued with these payload fields:
 * - `net.level_loading`: `level`. Two frames follow before the machine stops
 *   to load, in which to display a notice.
 * - `net.level_ready`: `level`. This machine has loaded.
 * - `net.player_ready`: `peerId`, `level`. Host only, once for each player,
 *   the host's own included: the time to spawn that player's object.
 */
class LevelSystem {
   public:
	/** Fills the new, empty scene of a level. */
	using Builder = std::function<void(Scene& level)>;

	/** All must outlive this object. */
	LevelSystem(NetSession& session, ReplicationSystem& replication, EventBus& events);
	~LevelSystem();

	LevelSystem(const LevelSystem&) = delete;
	LevelSystem& operator=(const LevelSystem&) = delete;

	/** Root scene that receives the levels. Null before one exists. */
	void setScene(Scene* root);

	/**
	 * Registers a level that code builds.
	 * @throws std::invalid_argument for an empty or taken name, or an empty builder.
	 */
	void registerLevel(const std::string& name, Builder builder);

	/**
	 * Registers a level saved with the SceneSerializer. The file is read
	 * whenever the level loads.
	 * @throws std::invalid_argument for an empty or taken name, or an empty path.
	 */
	void registerLevelFile(const std::string& name, const std::string& path);

	/**
	 * Host or offline: moves everybody to a level, which may be the current one.
	 * Loading begins within a later update(); `net.level_ready` reports the end.
	 * @throws std::logic_error on a client, or without a scene.
	 * @throws std::invalid_argument when the level is not registered.
	 */
	void change(const std::string& name);

	/** The loaded level, or empty. */
	const std::string& current() const {
		return m_current;
	}
	bool loading() const {
		return m_pending.has_value();
	}
	/** Host: the player has loaded the current level, and so has the host. */
	bool ready(uint32_t peerId) const;

	/**
	 * Informs peers and loads. Call once per frame, after NetSession::poll().
	 * @throws std::runtime_error on the host when a level file is unusable, and
	 *         whatever a builder throws. A client leaves the session instead.
	 */
	void update(double nowSeconds);

   private:
	enum class Message : uint8_t { Change = 0, Start = 1, Ready = 2 };

	/** Adds the level to the root scene. */
	using Loader = std::function<Scene*(Scene& root)>;

	struct Pending {
		std::string name;
		uint32_t frames = 0;
		/** When update() first saw this change. */
		std::optional<double> since;
	};
	/** What one client was told and has answered, by number of the change. */
	struct Peer {
		/** NetSession::linkNumber() to which the values below apply. */
		uint32_t link = 0;
		uint32_t announced = 0;
		uint32_t started = 0;
		uint32_t loaded = 0;
		/** The change for which `net.player_ready` was sent; outlasts a lost link. */
		uint32_t reported = 0;
		std::optional<double> deadline;
	};

	void add(const std::string& name, Loader loader);
	void begin(const std::string& name);
	void followSession();
	void informPeers(double nowSeconds);
	void reportReady(uint32_t peerId);
	/** Replaces the level. */
	void load(const std::string& name);
	void removeLevel();
	void send(uint32_t peerId, Message kind, const std::string& name = "");
	std::string receive(uint32_t peerId, const uint8_t* data, size_t size);
	std::string receiveFromHost(Message kind, uint32_t serial, const std::string& name);

	NetSession& m_session;
	ReplicationSystem& m_replication;
	EventBus& m_events;
	std::map<std::string, Loader> m_loaders;
	Scene* m_root = nullptr;
	Scene* m_level = nullptr;
	std::string m_current;
	/** Number of the latest change, by the host's count; 0 before the first. */
	uint32_t m_serial = 0;
	std::optional<Pending> m_pending;
	std::map<uint32_t, Peer> m_peers;
	bool m_hostReported = false;
	uint32_t m_sessionEpoch = 0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_LEVEL_LEVELSYSTEM_H
