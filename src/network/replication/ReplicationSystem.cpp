#include "ReplicationSystem.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <utility>

#include "../../physics/CharacterControllerComponent.h"
#include "../../physics/RigidBodyComponent.h"
#include "../../scene/Scene.h"
#include "../../serialization/PrefabManager.h"
#include "../wire/NetBuffer.h"
#include "NetworkIdentityComponent.h"

namespace bird {
namespace {

enum class Message : uint8_t { Updates = 0, Spawn = 1, Despawn = 2 };

/** Wide enough for EntityState::kMaxBits. */
constexpr unsigned kLengthBits = 13;
constexpr unsigned kRestBits = 4;
constexpr uint32_t kLongMotion = (1u << kRestBits) - 1u;
constexpr int kMaxDatagramsPerTick = 8;
constexpr float kOwnerPriority = 4.0f;
/** Seconds of updates for a crowded world; more means the host misbehaves. */
constexpr size_t kMaxEarlyUpdates = 16384;

void writeSeconds(BitWriter& writer, double seconds) {
	uint64_t raw = 0;
	std::memcpy(&raw, &seconds, sizeof(raw));
	writer.bits(static_cast<uint32_t>(raw), 32);
	writer.bits(static_cast<uint32_t>(raw >> 32), 32);
}

bool readSeconds(BitReader& reader, double& seconds) {
	uint32_t low = 0;
	uint32_t high = 0;
	if (!reader.bits(low, 32) || !reader.bits(high, 32)) return false;
	const uint64_t raw = (static_cast<uint64_t>(high) << 32) | low;
	std::memcpy(&seconds, &raw, sizeof(seconds));
	return std::isfinite(seconds);
}

bool skipBits(BitReader& reader, size_t count) {
	uint32_t ignored = 0;
	for (; count > 32; count -= 32) {
		if (!reader.bits(ignored, 32)) return false;
	}
	return count == 0 || reader.bits(ignored, static_cast<unsigned>(count));
}

/** The host decides where this object goes; local physics must not. */
void followHost(WorldObject& object) {
	for (const auto& component : object.getComponents()) {
		if (auto* body = dynamic_cast<RigidBodyComponent*>(component.get())) {
			if (body->getMotionType() == MotionType::Dynamic) {
				body->setMotionType(MotionType::Kinematic);
			}
		} else if (auto* character = dynamic_cast<CharacterControllerComponent*>(component.get())) {
			character->setSimulated(false);
		}
	}
}

void applyPose(WorldObject& object, const NetPose& pose) {
	// Unchanged setters are skipped: each one wakes the renderer and physics.
	if (object.getWorldPosition() != pose.position) object.setWorldPosition(pose.position);
	if (object.getWorldRotation() != pose.rotation) object.setWorldRotation(pose.rotation);
	if (object.getScale() != pose.scale) object.setScale(pose.scale);
}

void removeFromScene(WorldObject& object) {
	object.getParent()->removeChild(&object);
}

}  // namespace

void NetworkIdentityComponent::deinit() {
	if (m_system != nullptr) std::exchange(m_system, nullptr)->_forget(m_netId, *this);
}

ReplicationSystem::ReplicationSystem(NetSession& session) : m_session(session) {
	m_session.setReplicationHandler(
			[this](const uint8_t* data, size_t size) { return receive(data, size); });
}

ReplicationSystem::~ReplicationSystem() {
	m_session.setReplicationHandler({});
	for (auto& [id, entity] : m_hosted) entity.identity->_detach();
	for (auto& [id, entity] : m_mirrored) entity.identity->_detach();
}

WorldObject* ReplicationSystem::find(uint32_t netId) const {
	if (const auto entry = m_hosted.find(netId); entry != m_hosted.end()) {
		return &entry->second.state.object();
	}
	const auto entry = m_mirrored.find(netId);
	return entry == m_mirrored.end() ? nullptr : &entry->second.state.object();
}

void ReplicationSystem::_forget(uint32_t netId, const NetworkIdentityComponent& identity) {
	const auto mirrored = m_mirrored.find(netId);
	if (mirrored != m_mirrored.end() && mirrored->second.identity == &identity) {
		m_mirrored.erase(mirrored);
		return;
	}
	const auto hosted = m_hosted.find(netId);
	if (hosted == m_hosted.end() || hosted->second.identity != &identity) return;
	m_hosted.erase(hosted);
	ByteWriter message;
	message.u8(static_cast<uint8_t>(Message::Despawn));
	message.u32(netId);
	for (auto& [peerId, client] : m_clients) {
		if (client.views.erase(netId) == 0) continue;
		m_session.sendReplication(
				peerId, NetChannel::Reliable, message.data().data(), message.data().size());
	}
}

// ------------------------------------------------------------------- session

void ReplicationSystem::followSession() {
	if (m_session.epoch() != m_sessionEpoch) {
		m_sessionEpoch = m_session.epoch();
		m_clients.clear();
		dropMirrored();
	} else if (m_session.role() != NetRole::Client && !m_mirrored.empty()) {
		dropMirrored();
	}
	if (m_session.role() == NetRole::Client && m_session.active()) dropHosted();
}

void ReplicationSystem::dropHosted() {
	while (!m_hosted.empty()) removeFromScene(m_hosted.begin()->second.state.object());
}

void ReplicationSystem::dropMirrored() {
	m_early.clear();
	m_earlyCount = 0;
	m_newestNetId = 0;
	while (!m_mirrored.empty()) removeFromScene(m_mirrored.begin()->second.state.object());
}

// ---------------------------------------------------------------------- host

WorldObject* ReplicationSystem::spawn(const std::string& prefab, const WorldVector3& position,
		const Quaternion& rotation, uint32_t ownerPeerId) {
	if (m_session.role() == NetRole::Client) {
		throw std::logic_error("ReplicationSystem: only the host spawns objects");
	}
	if (m_scene == nullptr) throw std::logic_error("ReplicationSystem: no scene to spawn into");
	if (!std::isfinite(position.x + position.y + position.z)) {
		throw std::invalid_argument("ReplicationSystem: the spawn position is non-finite");
	}
	_own<WorldObject> object = PrefabManager::get()->instantiatePrefabDetached(prefab);
	if (!object) {
		throw std::invalid_argument("ReplicationSystem: unknown prefab '" + prefab + "'");
	}
	object->setWorldPosition(position);
	object->setWorldRotation(rotation);
	const uint32_t netId = m_nextNetId++;
	Hosted& entity = m_hosted.try_emplace(netId, *object, prefab, ownerPeerId).first->second;
	auto identity = _own_mk<NetworkIdentityComponent>(*this, netId, ownerPeerId, true);
	entity.identity = identity.get();
	object->addComponent(std::move(identity));
	WorldObject* spawned = object.get();
	m_scene->addChild(std::move(object));
	return spawned;
}

void ReplicationSystem::despawn(WorldObject* object) {
	if (m_session.role() == NetRole::Client) {
		throw std::logic_error("ReplicationSystem: only the host despawns objects");
	}
	const auto entry = std::find_if(m_hosted.begin(), m_hosted.end(),
			[object](const auto& hosted) { return &hosted.second.state.object() == object; });
	if (entry == m_hosted.end()) {
		throw std::invalid_argument("ReplicationSystem: the object was not spawned here");
	}
	removeFromScene(*object);
}

void ReplicationSystem::replicate(double nowSeconds, double tickSeconds) {
	followSession();
	if (m_session.role() != NetRole::Host) return;
	updateClients();
	if (m_clients.empty()) return;
	m_tick++;
	m_tickSeconds = tickSeconds;
	captureAll();
	for (auto& [peerId, client] : m_clients) {
		settleDatagrams(peerId, client);
		announce(peerId, client);
		sendUpdates(peerId, client, nowSeconds);
	}
}

void ReplicationSystem::updateClients() {
	const auto& roster = m_session.roster();
	for (const auto& [peerId, name] : roster) {
		if (peerId != kHostPeerId) m_clients.try_emplace(peerId);
	}
	for (auto client = m_clients.begin(); client != m_clients.end();) {
		if (roster.count(client->first) != 0) {
			++client;
			continue;
		}
		const uint32_t departed = client->first;
		client = m_clients.erase(client);
		std::vector<uint32_t> orphans;
		for (auto& [netId, entity] : m_hosted) {
			if (entity.ownerPeerId == departed) orphans.push_back(netId);
		}
		// By id: removing one object may remove others along with it.
		for (const uint32_t netId : orphans) {
			if (WorldObject* orphan = find(netId)) removeFromScene(*orphan);
		}
	}
}

void ReplicationSystem::settleDatagrams(uint32_t peerId, Client& client) {
	for (const NetConnection::Outcome& outcome : m_session.takeReplicationOutcomes(peerId)) {
		const auto datagram = client.inFlight.find(outcome.tag);
		if (datagram == client.inFlight.end()) continue;
		for (const uint32_t netId : datagram->second.netIds) {
			const auto view = client.views.find(netId);
			if (view == client.views.end()) continue;
			if (outcome.delivered) {
				view->second.acknowledged =
						std::max(view->second.acknowledged, datagram->second.tick);
			} else {
				view->second.sent = view->second.acknowledged;	// send again
			}
		}
		client.inFlight.erase(datagram);
	}
}

void ReplicationSystem::captureAll() {
	for (auto& [netId, entity] : m_hosted) {
		const bool first = entity.words.empty();
		m_scratch = entity.words;
		entity.state.capture(entity.words);
		if (first) {
			entity.changedAt.assign(entity.words.size(), m_tick);
			entity.lastChange = m_tick;
			entity.restedAt = m_tick;
			continue;
		}
		bool moved = false;
		for (size_t word = 0; word < entity.words.size(); word++) {
			if (entity.words[word] == m_scratch[word]) continue;
			entity.changedAt[word] = m_tick;
			entity.lastChange = m_tick;
			moved = moved || word < EntityState::kPoseWords;
		}
		if (!moved) entity.restedAt = m_tick;
	}
}

void ReplicationSystem::announce(uint32_t peerId, Client& client) {
	if (client.views.size() == m_hosted.size()) return;	 // views only name live objects
	for (const auto& [netId, entity] : m_hosted) {
		if (!client.views.try_emplace(netId, View{m_tick, m_tick, 0.0f}).second) continue;
		ByteWriter message;
		message.u8(static_cast<uint8_t>(Message::Spawn));
		message.u32(netId);
		message.u32(entity.ownerPeerId);
		message.str16(entity.prefab);
		message.u32(entity.state.layoutHash());
		message.u32(m_tick);
		uint8_t state[8 + EntityState::kMaxBits / 8];
		BitWriter writer(state, sizeof(state));
		writeSeconds(writer, m_tickSeconds);
		for (size_t word = 0; word < entity.words.size(); word++) {
			writer.bits(entity.words[word], entity.state.bits()[word]);
		}
		message.bytes(state, writer.byteCount());
		m_session.sendReplication(
				peerId, NetChannel::Reliable, message.data().data(), message.data().size());
	}
}

bool ReplicationSystem::writeUpdate(
		BitWriter& writer, uint32_t netId, const Hosted& entity, const View& view) {
	const std::vector<uint8_t>& bits = entity.state.bits();
	size_t length = kRestBits + bits.size();
	for (size_t word = 0; word < bits.size(); word++) {
		if (entity.changedAt[word] > view.acknowledged) length += bits[word];
	}
	const BitWriter::Mark start = writer.mark();
	writer.varU32(netId);
	writer.bits(static_cast<uint32_t>(length), kLengthBits);
	writer.bits(std::min(m_tick - entity.restedAt, kLongMotion), kRestBits);
	for (size_t word = 0; word < bits.size(); word++) {
		const bool changed = entity.changedAt[word] > view.acknowledged;
		writer.boolean(changed);
		if (changed) writer.bits(entity.words[word], bits[word]);
	}
	if (!writer.overflowed()) return true;
	writer.restore(start);
	return false;
}

void ReplicationSystem::sendUpdates(uint32_t peerId, Client& client, double nowSeconds) {
	struct Candidate {
		uint32_t netId;
		const Hosted* entity;
		View* view;
	};
	std::vector<Candidate> candidates;
	for (const auto& [netId, entity] : m_hosted) {
		View& view = client.views.at(netId);
		if (entity.lastChange <= view.sent) continue;
		// Waiting raises priority, so a full link still updates everything in turn.
		view.priority += entity.ownerPeerId == peerId ? kOwnerPriority : 1.0f;
		candidates.push_back({netId, &entity, &view});
	}
	std::stable_sort(candidates.begin(), candidates.end(),
			[](const Candidate& left, const Candidate& right) {
				return left.view->priority > right.view->priority;
			});

	size_t budget = m_session.unreliableBudget(peerId, nowSeconds);
	auto next = candidates.begin();
	for (int count = 0; count < kMaxDatagramsPerTick && budget > 0 && next != candidates.end();
			count++) {
		uint8_t buffer[NetSession::kMaxUnreliable];
		BitWriter writer(buffer, sizeof(buffer));
		writer.bits(static_cast<uint32_t>(Message::Updates), 8);
		writer.bits(m_tick, 32);
		writeSeconds(writer, m_tickSeconds);
		Datagram datagram{m_tick, {}};
		while (next != candidates.end() &&
				writeUpdate(writer, next->netId, *next->entity, *next->view)) {
			next->view->sent = m_tick;
			next->view->priority = 0.0f;
			datagram.netIds.push_back(next->netId);
			++next;
		}
		const uint32_t tag = m_nextTag;
		m_nextTag = m_nextTag % NetSession::kMaxTag + 1;
		client.inFlight[tag] = std::move(datagram);
		m_session.sendReplication(peerId, NetChannel::Unreliable, buffer, writer.byteCount(), tag);
		budget -= std::min(budget, writer.byteCount());
	}
}

// -------------------------------------------------------------------- client

std::string ReplicationSystem::receive(const uint8_t* data, size_t size) {
	followSession();
	const std::string malformed = "invalid replication data";
	if (size == 0) return malformed;
	switch (static_cast<Message>(data[0])) {
		case Message::Updates:
			return receiveUpdates(data + 1, size - 1) ? "" : malformed;
		case Message::Spawn:
			return receiveSpawn(data + 1, size - 1);
		case Message::Despawn:
			return receiveDespawn(data + 1, size - 1) ? "" : malformed;
	}
	return malformed;
}

std::string ReplicationSystem::receiveSpawn(const uint8_t* data, size_t size) {
	const std::string malformed = "invalid replication data";
	ByteReader header(data, size);
	uint32_t netId = 0;
	uint32_t owner = 0;
	uint32_t hash = 0;
	uint32_t tick = 0;
	std::string prefab;
	if (!header.u32(netId) || !header.u32(owner) || !header.str16(prefab) || !header.u32(hash) ||
			!header.u32(tick) || netId <= m_newestNetId) {
		return malformed;
	}
	if (m_scene == nullptr) return "no scene to spawn into";
	PrefabManager* prefabs = PrefabManager::get();
	if (!prefabs->hasPrefab(prefab)) return "unknown prefab '" + prefab + "'";
	_own<WorldObject> object = prefabs->instantiatePrefabDetached(prefab);
	if (!object) return "unusable prefab '" + prefab + "'";

	Mirrored entity(*object);
	const std::vector<uint8_t>& bits = entity.state.bits();
	if (entity.state.layoutHash() != hash) return "prefab '" + prefab + "' differs from the host's";
	BitReader reader(data + (size - header.remaining()), header.remaining());
	double tickSeconds = 0.0;
	if (!readSeconds(reader, tickSeconds)) return malformed;
	entity.words.resize(bits.size());
	for (size_t word = 0; word < bits.size(); word++) {
		if (!reader.bits(entity.words[word], bits[word])) return malformed;
	}
	NetPose pose;
	if (!reader.exhausted() || !EntityState::decodePose(entity.words, pose) ||
			!entity.state.applyFields(entity.words, std::vector<bool>(bits.size(), true))) {
		return malformed;
	}
	applyPose(*object, pose);
	followHost(*object);
	entity.motion.push(tickSeconds, pose);
	entity.tick = tick;
	m_newestNetId = netId;

	auto identity = _own_mk<NetworkIdentityComponent>(*this, netId, owner, false);
	entity.identity = identity.get();
	object->addComponent(std::move(identity));
	Mirrored& stored = m_mirrored.emplace(netId, std::move(entity)).first->second;
	bool valid = true;
	if (const auto early = m_early.find(netId); early != m_early.end()) {
		for (const EarlyUpdate& update : early->second) {
			BitReader updateReader(update.bytes.data(), update.bytes.size());
			valid = valid && applyUpdate(stored, updateReader, update.tick, update.tickSeconds);
		}
		m_earlyCount -= early->second.size();
		m_early.erase(early);
	}
	// Last, because init() may run game code that removes the object again.
	m_scene->addChild(std::move(object));
	return valid ? "" : malformed;
}

bool ReplicationSystem::receiveDespawn(const uint8_t* data, size_t size) {
	ByteReader reader(data, size);
	uint32_t netId = 0;
	if (!reader.u32(netId) || !reader.exhausted() || netId > m_newestNetId) return false;
	const auto entry = m_mirrored.find(netId);
	if (entry != m_mirrored.end()) removeFromScene(entry->second.state.object());
	return true;
}

bool ReplicationSystem::receiveUpdates(const uint8_t* data, size_t size) {
	BitReader reader(data, size);
	uint32_t tick = 0;
	double tickSeconds = 0.0;
	if (!reader.bits(tick, 32) || !readSeconds(reader, tickSeconds)) return false;
	while (reader.remainingBits() >= 8) {
		uint32_t netId = 0;
		uint32_t length = 0;
		if (!reader.varU32(netId) || !reader.bits(length, kLengthBits) ||
				length > reader.remainingBits()) {
			return false;
		}
		const size_t end = reader.remainingBits() - length;
		const auto entry = m_mirrored.find(netId);
		if (entry != m_mirrored.end()) {
			if (tick <= entry->second.tick) {
				if (!skipBits(reader, length)) return false;  // overtaken by a newer update
			} else if (!applyUpdate(entry->second, reader, tick, tickSeconds)) {
				return false;
			}
		} else if (netId <= m_newestNetId) {
			if (!skipBits(reader, length)) return false;  // already despawned
		} else {
			// The host counts this as delivered and will not repeat the values.
			if (++m_earlyCount > kMaxEarlyUpdates) return false;
			EarlyUpdate update{tick, tickSeconds, length, std::vector<uint8_t>((length + 7) / 8)};
			BitWriter writer(update.bytes.data(), update.bytes.size());
			for (size_t left = length; left > 0;) {
				const auto count = static_cast<unsigned>(std::min<size_t>(left, 32));
				uint32_t value = 0;
				if (!reader.bits(value, count)) return false;
				writer.bits(value, count);
				left -= count;
			}
			m_early[netId].push_back(std::move(update));
		}
		if (reader.remainingBits() != end) return false;
	}
	return reader.exhausted();
}

bool ReplicationSystem::applyUpdate(
		Mirrored& entity, BitReader& reader, uint32_t tick, double tickSeconds) {
	uint32_t moving = 0;
	if (!reader.bits(moving, kRestBits)) return false;
	const std::vector<uint8_t>& bits = entity.state.bits();
	std::vector<uint32_t> words = entity.words;
	std::vector<bool> changed(bits.size());
	for (size_t word = 0; word < bits.size(); word++) {
		bool present = false;
		if (!reader.boolean(present)) return false;
		if (present && !reader.bits(words[word], bits[word])) return false;
		changed[word] = present;
	}
	if (tick <= entity.tick) return true;  // early updates may be out of order
	NetPose pose;
	if (!EntityState::decodePose(words, pose) || !entity.state.applyFields(words, changed)) {
		return false;
	}
	entity.words = std::move(words);
	entity.tick = tick;
	if (moving > 0 && moving < kLongMotion) {
		entity.motion.holdUntil(tickSeconds - moving / double(m_session.settings().tickRate));
	}
	entity.motion.push(tickSeconds, pose);
	return true;
}

void ReplicationSystem::present() {
	followSession();
	if (m_mirrored.empty() || !m_session.clock().synchronized()) return;
	const double server = m_session.serverSeconds();
	// State needs half a round trip to get here, so the delay counts from there.
	const double target = server - m_session.clock().roundTripSeconds() * 0.5 -
						  m_session.settings().interpolationDelay;
	const double elapsed = std::max(0.0, server - m_serverSeconds);
	m_shownSeconds = glideToward(m_shownSeconds, elapsed, target);
	m_serverSeconds = server;
	for (auto& [netId, entity] : m_mirrored) {
		NetPose pose;
		if (entity.motion.sample(m_shownSeconds, pose)) applyPose(entity.state.object(), pose);
	}
}

}  // namespace bird
