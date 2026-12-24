#include "LevelSystem.h"

#include <algorithm>
#include <exception>
#include <iterator>
#include <stdexcept>
#include <utility>
#include <vector>

#include "../../events/EventBus.h"
#include "../../platform/Log.h"
#include "../../scene/Scene.h"
#include "../../serialization/SceneSerializer.h"
#include "../wire/NetBuffer.h"

namespace bird {
namespace {

/** So that a loading notice reaches the screen before the machine stops. */
constexpr uint32_t kFramesBeforeLoading = 3;
/** Time for the announcement to arrive, repeated if lost, before the host falls silent. */
constexpr double kNoticeSeconds = 0.5;

EventPayload describe(const std::string& level) {
	EventPayload payload;
	payload.set("level", level);
	return payload;
}

}  // namespace

LevelSystem::LevelSystem(NetSession& session, ReplicationSystem& replication, EventBus& events)
	: m_session(session), m_replication(replication), m_events(events) {
	m_replication._setLevelPort([this](uint32_t peerId, const uint8_t* data,
										size_t size) { return receive(peerId, data, size); },
			[this](uint32_t peerId) { return ready(peerId); });
}

LevelSystem::~LevelSystem() {
	m_replication._setLevelPort({}, {});
}

void LevelSystem::setScene(Scene* root) {
	m_root = root;
	m_level = nullptr;
	m_current.clear();
	m_pending.reset();
}

void LevelSystem::registerLevel(const std::string& name, Builder builder) {
	if (!builder) throw std::invalid_argument("LevelSystem: '" + name + "' has no builder");
	add(name, [builder = std::move(builder)](Scene& root) {
		auto level = _own_mk<Scene>();
		Scene* added = level.get();
		root.addChild(std::move(level));
		try {
			builder(*added);
		} catch (...) {
			root.removeChild(added);
			throw;
		}
		return added;
	});
}

void LevelSystem::registerLevelFile(const std::string& name, const std::string& path) {
	if (path.empty()) throw std::invalid_argument("LevelSystem: '" + name + "' has no path");
	add(name, [name, path](Scene& root) {
		std::string error;
		_own<Scene> level = SceneSerializer::loadSceneFromFile(path, &error);
		if (!level) throw std::runtime_error("LevelSystem: level '" + name + "': " + error);
		Scene* added = level.get();
		root.addChild(std::move(level));
		return added;
	});
}

void LevelSystem::add(const std::string& name, Loader loader) {
	if (name.empty()) throw std::invalid_argument("LevelSystem: a level needs a name");
	if (!m_loaders.try_emplace(name, std::move(loader)).second) {
		throw std::invalid_argument("LevelSystem: '" + name + "' is registered already");
	}
}

void LevelSystem::change(const std::string& name) {
	if (m_session.role() == NetRole::Client) {
		throw std::logic_error("LevelSystem: only the host changes the level");
	}
	if (m_root == nullptr) throw std::logic_error("LevelSystem: no scene to load into");
	if (m_loaders.count(name) == 0) {
		throw std::invalid_argument("LevelSystem: unknown level '" + name + "'");
	}
	followSession();
	m_serial++;
	m_hostReported = false;
	begin(name);
}

void LevelSystem::begin(const std::string& name) {
	m_pending = Pending{name, 0, std::nullopt};
	m_events.emit("net.level_loading", describe(name));
}

bool LevelSystem::ready(uint32_t peerId) const {
	if (m_serial == 0) return true;	 // this game has no levels
	const auto peer = m_peers.find(peerId);
	return !loading() && peer != m_peers.end() && peer->second.loaded == m_serial;
}

void LevelSystem::followSession() {
	if (m_session.epoch() == m_sessionEpoch) return;
	m_sessionEpoch = m_session.epoch();
	m_peers.clear();
	if (m_session.role() == NetRole::Client) {
		m_serial = 0;  // the host counts from here on
		m_pending.reset();
		return;
	}
	if (m_session.role() != NetRole::Host) return;
	m_hostReported = false;
	const std::string first = m_session.settings().scene;
	if (!loading() && first != m_current && m_loaders.count(first) != 0 && m_root != nullptr) {
		change(first);
	} else if (!m_current.empty()) {
		m_session.setScene(m_current);
	}
}

void LevelSystem::update(double nowSeconds) {
	followSession();
	if (m_session.role() == NetRole::Host && m_serial != 0) informPeers(nowSeconds);
	if (!m_pending) return;
	if (!m_pending->since) m_pending->since = nowSeconds;
	const double notice =
			m_peers.empty() || m_session.role() != NetRole::Host ? 0.0 : kNoticeSeconds;
	if (++m_pending->frames < kFramesBeforeLoading || nowSeconds - *m_pending->since < notice) {
		return;
	}
	const std::string name = m_pending->name;
	if (m_session.role() == NetRole::Client) {
		try {
			load(name);
		} catch (const std::exception& error) {
			platform::log(platform::LogLevel::Error, "Level '" + name + "': " + error.what());
			m_pending.reset();
			m_session._abandon("level '" + name + "' failed to load");
			return;
		}
	} else {
		m_replication._clearLevel();
		load(name);
	}
	m_pending.reset();
	m_current = name;
	m_events.emit("net.level_ready", describe(name));
	if (m_session.role() == NetRole::Client) {
		send(kHostPeerId, Message::Ready);
	} else if (m_session.role() == NetRole::Host) {
		m_session.setScene(name);
		informPeers(nowSeconds);
	}
}

void LevelSystem::informPeers(double nowSeconds) {
	const auto& roster = m_session.roster();
	for (auto peer = m_peers.begin(); peer != m_peers.end();) {
		peer = roster.count(peer->first) != 0 ? std::next(peer) : m_peers.erase(peer);
	}
	if (!loading() && !m_hostReported) {
		m_hostReported = true;
		if (roster.count(kHostPeerId) != 0) reportReady(kHostPeerId);
	}
	std::vector<uint32_t> late;
	for (const auto& [peerId, name] : roster) {
		if (peerId == kHostPeerId) continue;
		Peer& peer = m_peers[peerId];
		const uint32_t link = m_session.linkNumber(peerId);
		if (peer.link != link) {
			const uint32_t reported = peer.reported;
			peer = Peer{};
			peer.link = link;
			peer.reported = reported;
		}
		if (link == 0) continue;  // the link failed; the player may return
		if (peer.announced != m_serial) {
			peer.announced = m_serial;
			peer.deadline.reset();
			m_replication._concealLevel(peerId);
			send(peerId, Message::Change, loading() ? m_pending->name : m_current);
			m_session._setPatient(peerId, true);
		}
		if (loading()) continue;
		if (peer.started != m_serial) {
			peer.started = m_serial;
			send(peerId, Message::Start);
		} else if (peer.loaded != m_serial) {
			// Counted from the second frame, since the first one included the host's own loading.
			if (!peer.deadline) peer.deadline = nowSeconds + m_session.settings().loadSeconds;
			if (nowSeconds > *peer.deadline) late.push_back(peerId);
		}
		if (peer.loaded == m_serial && peer.reported != m_serial) {
			peer.reported = m_serial;
			reportReady(peerId);
		}
	}
	for (const uint32_t peerId : late) m_session.kick(peerId, "loading took too long");
}

void LevelSystem::reportReady(uint32_t peerId) {
	EventPayload payload = describe(m_current);
	payload.set("peerId", static_cast<int64_t>(peerId));
	m_events.emit("net.player_ready", std::move(payload));
}

void LevelSystem::load(const std::string& name) {
	removeLevel();
	if (m_root == nullptr) throw std::logic_error("LevelSystem: no scene to load into");
	m_level = m_loaders.at(name)(*m_root);
}

void LevelSystem::removeLevel() {
	Scene* level = std::exchange(m_level, nullptr);
	m_current.clear();
	if (level == nullptr) return;
	// The game may have removed the level itself.
	const auto& scenes = m_root->getChildrenScenes();
	if (std::find(scenes.begin(), scenes.end(), level) != scenes.end()) m_root->removeChild(level);
}

void LevelSystem::send(uint32_t peerId, Message kind, const std::string& name) {
	ByteWriter message;
	message.u8(static_cast<uint8_t>(kind));
	message.u32(m_serial);
	message.str16(name);
	m_replication._sendLevel(peerId, message.data().data(), message.data().size());
}

std::string LevelSystem::receive(uint32_t peerId, const uint8_t* data, size_t size) {
	followSession();
	const std::string invalid = "invalid level message";
	ByteReader reader(data, size);
	uint8_t kind = 0;
	uint32_t serial = 0;
	std::string name;
	if (!reader.u8(kind) || !reader.u32(serial) || !reader.str16(name) || !reader.exhausted() ||
			serial == 0) {
		return invalid;
	}
	if (m_session.role() == NetRole::Client) {
		return receiveFromHost(static_cast<Message>(kind), serial, name);
	}
	const auto peer = m_peers.find(peerId);
	if (static_cast<Message>(kind) != Message::Ready || !name.empty() || peer == m_peers.end() ||
			serial > peer->second.announced) {
		return invalid;
	}
	if (serial == m_serial) {
		peer->second.loaded = serial;
		m_session._setPatient(peerId, false);
	}
	return "";
}

std::string LevelSystem::receiveFromHost(Message kind, uint32_t serial, const std::string& name) {
	switch (kind) {
		case Message::Change:
			if (serial <= m_serial) return "invalid level message";
			if (m_loaders.count(name) == 0) return "unknown level '" + name + "'";
			m_serial = serial;
			m_session._setPatient(kHostPeerId, true);
			begin(name);
			return "";
		case Message::Start:
			if (serial != m_serial) return "";
			m_session._setPatient(kHostPeerId, false);
			// Simulated time stood still while the host was loading.
			m_session._resetClock();
			return "";
		case Message::Ready:
			break;
	}
	return "invalid level message";
}

}  // namespace bird
