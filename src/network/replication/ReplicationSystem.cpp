#include "ReplicationSystem.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <optional>
#include <stdexcept>
#include <utility>

#include "../../physics/CharacterControllerComponent.h"
#include "../../physics/PhysicsWorld.h"
#include "../../physics/RigidBodyComponent.h"
#include "../../platform/Log.h"
#include "../../scene/Scene.h"
#include "../../serialization/PrefabManager.h"
#include "../wire/NetBuffer.h"
#include "NetworkIdentityComponent.h"

namespace bird {
namespace {

enum class Message : uint8_t {
	Updates = 0,
	Spawn = 1,
	Despawn = 2,
	Inputs = 3,
	Result = 4,
	Call = 5,
	Level = 6
};

/** Wide enough for EntityState::kMaxBits. */
constexpr unsigned kLengthBits = 13;
constexpr unsigned kRestBits = 4;
constexpr uint32_t kLongMotion = (1u << kRestBits) - 1u;
constexpr int kMaxDatagramsPerTick = 8;
constexpr float kOwnerPriority = 4.0f;
/** An object leaves view this much farther away than it enters. */
constexpr float kLeaveFactor = 1.1f;
/** Many seconds of datagrams; more means the host misbehaves. */
constexpr size_t kMaxEarlyUpdates = 4096;
/** How far a client's claim about its display may stray from the measured delay. */
constexpr double kViewTolerance = 0.15;
/** Repeated in every datagram, so that single losses go unnoticed. */
constexpr size_t kInputsPerDatagram = 8;
constexpr unsigned kInputCountBits = 3;
constexpr unsigned kInputSizeBits = 9;
static_assert(NetInput::kMaxBytes * 8 < (1u << kInputSizeBits), "input size field");
/** Without input for this many steps, a character stops walking. */
constexpr uint32_t kAbandonedSteps = 15;

void writeDouble(BitWriter& writer, double value) {
	uint64_t raw = 0;
	std::memcpy(&raw, &value, sizeof(raw));
	writer.bits(static_cast<uint32_t>(raw), 32);
	writer.bits(static_cast<uint32_t>(raw >> 32), 32);
}

bool readDouble(BitReader& reader, double& value) {
	uint32_t low = 0;
	uint32_t high = 0;
	if (!reader.bits(low, 32) || !reader.bits(high, 32)) return false;
	const uint64_t raw = (static_cast<uint64_t>(high) << 32) | low;
	std::memcpy(&value, &raw, sizeof(value));
	return std::isfinite(value);
}

/** Copies `count` bits between a reader and a writer of ample size. */
bool copyBits(BitReader& reader, BitWriter& writer, size_t count) {
	while (count > 0) {
		const auto part = static_cast<unsigned>(std::min<size_t>(count, 32));
		uint32_t value = 0;
		if (!reader.bits(value, part)) return false;
		writer.bits(value, part);
		count -= part;
	}
	return true;
}

void writeVector(BitWriter& writer, const Vector3& value) {
	for (int axis = 0; axis < 3; axis++) writer.f32(value[axis]);
}

bool readVector(BitReader& reader, Vector3& value) {
	return reader.f32(value.x) && reader.f32(value.y) && reader.f32(value.z) &&
		   std::isfinite(value.x + value.y + value.z);
}

void writeState(BitWriter& writer, const CharacterState& state) {
	for (int axis = 0; axis < 3; axis++) writeDouble(writer, state.position[axis]);
	for (int part = 0; part < 4; part++) writer.f32(state.rotation[part]);
	writeVector(writer, state.velocity);
	writeVector(writer, state.knockback);
}

bool readState(BitReader& reader, CharacterState& state) {
	for (int axis = 0; axis < 3; axis++) {
		if (!readDouble(reader, state.position[axis])) return false;
	}
	for (int part = 0; part < 4; part++) {
		if (!reader.f32(state.rotation[part])) return false;
	}
	const float length = glm::length(state.rotation);
	return std::fabs(length - 1.0f) < 0.01f && readVector(reader, state.velocity) &&
		   readVector(reader, state.knockback);
}

template <typename T>
T* findComponent(WorldObject& object) {
	for (const auto& component : object.getComponents()) {
		if (auto* found = dynamic_cast<T*>(component.get())) return found;
	}
	return nullptr;
}

NetworkInputSource* findInput(WorldObject& object) {
	auto* source = findComponent<NetworkInputSource>(object);
	return source != nullptr && source->_takesInput() ? source : nullptr;
}

/** The local player's input for this step, or empty when there is none. */
std::optional<NetInput> sample(NetworkInputSource& source) {
	NetInput input;
	BitWriter writer(input.bytes.data(), input.bytes.size());
	if (!source._sample(writer)) return std::nullopt;
	if (writer.overflowed()) {
		throw std::length_error("ReplicationSystem: a player input exceeds 32 bytes");
	}
	input.bitCount = static_cast<uint16_t>(writer.bitCount());
	return input;
}

bool apply(NetworkInputSource& target, const NetInput& input, float fixedDelta) {
	BitReader reader(input.bytes.data(), input.bytes.size());
	return target._apply(reader, fixedDelta);
}

bool skipBits(BitReader& reader, size_t count) {
	uint32_t ignored = 0;
	for (; count > 32; count -= 32) {
		if (!reader.bits(ignored, 32)) return false;
	}
	return count == 0 || reader.bits(ignored, static_cast<unsigned>(count));
}

/** The host decides where this object goes; local physics must not. */
void followHost(WorldObject& object, bool predicted) {
	for (const auto& component : object.getComponents()) {
		if (auto* body = dynamic_cast<RigidBodyComponent*>(component.get())) {
			if (body->getMotionType() == MotionType::Dynamic) {
				body->setMotionType(MotionType::Kinematic);
			}
		} else if (auto* character = dynamic_cast<CharacterControllerComponent*>(component.get())) {
			character->setSimulated(predicted);
		}
	}
}

void applyPose(WorldObject& object, const NetPose& pose) {
	// Unchanged setters are skipped: each one wakes the renderer and physics.
	if (object.getWorldPosition() != pose.position) object.setWorldPosition(pose.position);
	if (object.getWorldRotation() != pose.rotation) object.setWorldRotation(pose.rotation);
	if (object.getScale() != pose.scale) object.setScale(pose.scale);
}

/** What queries can hit of an object, or null. */
const Component* findCollider(WorldObject& object, PhysicsWorld*& world) {
	for (const auto& component : object.getComponents()) {
		if (const auto* body = dynamic_cast<const RigidBodyComponent*>(component.get())) {
			world = body->getWorld();
		} else if (const auto* character =
						   dynamic_cast<const CharacterControllerComponent*>(component.get())) {
			world = character->getWorld();
		} else {
			continue;
		}
		if (world != nullptr) return component.get();
	}
	return nullptr;
}

void removeFromScene(WorldObject& object) {
	object.getParent()->removeChild(&object);
}

}  // namespace

void NetworkIdentityComponent::deinit() {
	if (m_system != nullptr) std::exchange(m_system, nullptr)->_forget(m_netId, *this);
}

std::optional<double> NetworkIdentityComponent::_shownSeconds() const {
	if (m_system == nullptr) return std::nullopt;
	return m_system->_shownSeconds(m_netId);
}

const NetworkIdentityComponent* NetworkIdentityComponent::find(WorldObject& object) {
	for (const auto& component : object.getComponents()) {
		const auto* identity = dynamic_cast<const NetworkIdentityComponent*>(component.get());
		if (identity != nullptr) return identity;
	}
	return nullptr;
}

ReplicationSystem::ReplicationSystem(NetSession& session) : m_session(session) {
	m_session.setReplicationHandler([this](uint32_t peerId, const uint8_t* data, size_t size) {
		return receive(peerId, data, size);
	});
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
		m_steered.erase(std::remove(m_steered.begin(), m_steered.end(), netId), m_steered.end());
		m_mirrored.erase(mirrored);
		return;
	}
	const auto hosted = m_hosted.find(netId);
	if (hosted == m_hosted.end() || hosted->second.identity != &identity) return;
	if (m_callPort != nullptr) m_callPort->beforeDespawn(netId);
	if (m_steering == &hosted->second) m_steering = nullptr;
	m_hosted.erase(netId);
	m_steered.erase(std::remove(m_steered.begin(), m_steered.end(), netId), m_steered.end());
	for (auto& [peerId, client] : m_clients) conceal(peerId, client, netId);
}

bool ReplicationSystem::_knows(uint32_t peerId, uint32_t netId) const {
	const auto client = m_clients.find(peerId);
	return client != m_clients.end() && client->second.link == m_session.linkNumber(peerId) &&
		   client->second.views.count(netId) != 0;
}

size_t ReplicationSystem::visibleCount(uint32_t peerId) const {
	const auto client = m_clients.find(peerId);
	return client == m_clients.end() ? 0 : client->second.views.size();
}

void ReplicationSystem::_sendCall(
		uint32_t peerId, NetChannel channel, const uint8_t* data, size_t size) {
	ByteWriter message;
	message.reserve(size + 1);
	message.u8(static_cast<uint8_t>(Message::Call));
	message.bytes(data, size);
	m_session.sendReplication(peerId, channel, message.data().data(), message.data().size());
}

void ReplicationSystem::_setLevelPort(
		LevelHandler handler, std::function<bool(uint32_t)> accepts) {
	m_levelHandler = std::move(handler);
	m_accepts = std::move(accepts);
}

void ReplicationSystem::_sendLevel(uint32_t peerId, const uint8_t* data, size_t size) {
	ByteWriter message;
	message.reserve(size + 1);
	message.u8(static_cast<uint8_t>(Message::Level));
	message.bytes(data, size);
	m_session.sendReplication(
			peerId, NetChannel::Reliable, message.data().data(), message.data().size());
}

void ReplicationSystem::_concealLevel(uint32_t peerId) {
	const auto client = m_clients.find(peerId);
	if (client == m_clients.end()) return;
	std::vector<uint32_t> leaving;
	for (const auto& [netId, view] : client->second.views) {
		if (!view.entity->persistent) leaving.push_back(netId);
	}
	for (const uint32_t netId : leaving) conceal(peerId, client->second, netId);
}

void ReplicationSystem::_clearLevel() {
	std::vector<uint32_t> leaving;
	for (const auto& [netId, entity] : m_hosted) {
		if (!entity.persistent) leaving.push_back(netId);
	}
	removeHosted(leaving);
}

void ReplicationSystem::removeHosted(const std::vector<uint32_t>& netIds) {
	// By id: removing one object may remove others along with it.
	for (const uint32_t netId : netIds) {
		if (WorldObject* object = find(netId)) removeFromScene(*object);
	}
}

// ------------------------------------------------------------------- session

void ReplicationSystem::followSession() {
	if (m_session.epoch() != m_sessionEpoch) {
		m_sessionEpoch = m_session.epoch();
		m_clients.clear();
		m_viewpoints.clear();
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
	m_structure = 0;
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
	auto identity = _own_mk<NetworkIdentityComponent>(
			*this, netId, ownerPeerId, true, ownerPeerId == kHostPeerId);
	entity.identity = identity.get();
	object->addComponent(std::move(identity));
	if (findInput(*object) != nullptr) m_steered.push_back(netId);
	WorldObject* spawned = object.get();
	m_scene->addChild(std::move(object));
	return spawned;
}

void ReplicationSystem::despawn(WorldObject* object) {
	if (m_session.role() == NetRole::Client) {
		throw std::logic_error("ReplicationSystem: only the host despawns objects");
	}
	hostedEntry(object);
	removeFromScene(*object);
}

ReplicationSystem::Hosted& ReplicationSystem::hostedEntry(const WorldObject* object) {
	const auto entry = std::find_if(m_hosted.begin(), m_hosted.end(),
			[object](const auto& hosted) { return &hosted.second.state.object() == object; });
	if (entry == m_hosted.end()) {
		throw std::invalid_argument("ReplicationSystem: the object was not spawned here");
	}
	return entry->second;
}

void ReplicationSystem::setPersistent(WorldObject* object, bool persistent) {
	hostedEntry(object).persistent = persistent;
}

void ReplicationSystem::setViewDistance(WorldObject* object, float metres) {
	if (!(metres >= 0.0f) || !std::isfinite(metres)) {
		throw std::invalid_argument("ReplicationSystem: invalid view distance");
	}
	hostedEntry(object).viewDistance = metres;
}

void ReplicationSystem::setViewpoint(
		uint32_t peerId, const std::optional<WorldVector3>& position) {
	followSession();
	if (!position) {
		m_viewpoints.erase(peerId);
		return;
	}
	if (!std::isfinite(position->x + position->y + position->z)) {
		throw std::invalid_argument("ReplicationSystem: the viewpoint is non-finite");
	}
	// Players who have left would otherwise accumulate.
	if (m_session.roster().count(peerId) != 0) m_viewpoints[peerId] = *position;
}

void ReplicationSystem::replicate(double nowSeconds, double tickSeconds) {
	followSession();
	if (m_session.role() == NetRole::Client) sendInputs();
	if (m_session.role() != NetRole::Host) return;
	updateClients();
	if (m_clients.empty()) return;
	m_tick++;
	m_tickSeconds = tickSeconds;
	captureAll();
	locateObjects();
	for (auto& [peerId, client] : m_clients) {
		settleDatagrams(peerId, client);
		if (client.link == 0 || !accepts(peerId)) continue;
		updateViews(peerId, client);
		sendUpdates(peerId, client, nowSeconds);
	}
	for (const uint32_t netId : m_steered) {
		Hosted& entity = m_hosted.at(netId);
		const uint32_t owner = entity.ownerPeerId;
		if (owner == kHostPeerId || m_session.linkNumber(owner) == 0 || !accepts(owner)) continue;
		sendResult(owner, netId, entity);
	}
}

void ReplicationSystem::updateClients() {
	const auto& roster = m_session.roster();
	for (const auto& [peerId, name] : roster) {
		if (peerId == kHostPeerId) continue;
		Client& client = m_clients[peerId];
		const uint32_t link = m_session.linkNumber(peerId);
		if (client.link == link) continue;
		// A returning player starts afresh: nothing displayed, input numbered from 1.
		client = Client();
		client.link = link;
		for (const uint32_t netId : m_steered) {
			Hosted& entity = m_hosted.at(netId);
			if (entity.ownerPeerId != peerId) continue;
			entity.inputs = InputQueue();
			entity.newestInput = 0;
			entity.reported = {0, 0};
		}
	}
	for (auto client = m_clients.begin(); client != m_clients.end();) {
		if (roster.count(client->first) != 0) {
			++client;
			continue;
		}
		const uint32_t departed = client->first;
		client = m_clients.erase(client);
		m_viewpoints.erase(departed);
		std::vector<uint32_t> orphans;
		for (auto& [netId, entity] : m_hosted) {
			if (entity.ownerPeerId == departed) orphans.push_back(netId);
		}
		removeHosted(orphans);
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
	const double maxRewind = m_session.settings().maxRewind;
	for (auto& [netId, entity] : m_hosted) {
		const bool first = entity.words.empty();
		m_scratch = entity.words;
		entity.state.capture(entity.words);
		entity.position = entity.state.object().getWorldPosition();
		NetPose pose;
		if (maxRewind > 0.0 && EntityState::decodePose(entity.words, pose)) {
			entity.past.push(m_tickSeconds, pose);
			entity.past.discardBefore(m_tickSeconds - maxRewind);
		}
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

void ReplicationSystem::locateObjects() {
	m_everywhere.clear();
	m_nearby.clear();
	m_nearbyPositions.clear();
	m_owned.clear();
	float farthest = 0.0f;
	for (const auto& [netId, entity] : m_hosted) {
		const float distance = entity.viewDistance.value_or(m_session.settings().viewDistance);
		if (distance > 0.0f) {
			farthest = std::max(farthest, distance);
			m_nearby.push_back({netId, &entity});
			m_nearbyPositions.push_back(entity.position);
		} else {
			m_everywhere.push_back({netId, &entity});
		}
		if (entity.ownerPeerId != kHostPeerId) {
			m_owned[entity.ownerPeerId].push_back({netId, &entity});
		}
	}
	// Even when empty: the grid must not keep indices of an earlier tick.
	m_grid.rebuild(farthest > 0.0f ? farthest * kLeaveFactor : 1.0, m_nearbyPositions);
}

void ReplicationSystem::updateViews(uint32_t peerId, Client& client) {
	m_entering.clear();
	const auto show = [&](const Located& object) {
		const auto view = client.views.find(object.netId);
		if (view == client.views.end()) {
			m_entering.push_back(object);
		} else {
			view->second.shownAt = m_tick;
		}
	};
	const auto lookFrom = [&](const WorldVector3& viewpoint) {
		m_grid.visitNear(viewpoint, [&](size_t index) {
			const Located& object = m_nearby[index];
			const WorldVector3 offset = object.entity->position - viewpoint;
			double reach = object.entity->viewDistance.value_or(m_session.settings().viewDistance);
			// Leaving takes a longer way than entering, or an object on the edge would flicker.
			if (client.views.count(object.netId) != 0) reach *= kLeaveFactor;
			if (glm::dot(offset, offset) <= reach * reach) show(object);
		});
	};
	for (const Located& object : m_everywhere) show(object);
	const auto owned = m_owned.find(peerId);
	if (owned != m_owned.end()) {
		for (const Located& object : owned->second) show(object);
	}
	if (const auto chosen = m_viewpoints.find(peerId); chosen != m_viewpoints.end()) {
		lookFrom(chosen->second);
	} else if (owned != m_owned.end()) {
		for (const Located& object : owned->second) lookFrom(object.entity->position);
	}

	m_leaving.clear();
	for (const auto& [netId, view] : client.views) {
		if (view.shownAt != m_tick) m_leaving.push_back(netId);
	}
	for (const uint32_t netId : m_leaving) conceal(peerId, client, netId);
	// In the order of their creation, and each once although several viewpoints may see it.
	std::sort(m_entering.begin(), m_entering.end(),
			[](const Located& left, const Located& right) { return left.netId < right.netId; });
	for (const Located& object : m_entering) announce(peerId, client, object.netId, *object.entity);
}

void ReplicationSystem::announce(
		uint32_t peerId, Client& client, uint32_t netId, const Hosted& entity) {
	if (!client.views.try_emplace(netId, View{&entity, m_tick, m_tick, m_tick, 0.0f}).second) {
		return;
	}
	client.structure++;
	ByteWriter message;
	message.u8(static_cast<uint8_t>(Message::Spawn));
	message.u32(netId);
	message.u32(entity.ownerPeerId);
	message.str16(entity.prefab);
	message.u32(entity.state.layoutHash());
	message.u32(m_tick);
	uint8_t state[8 + EntityState::kMaxBits / 8];
	BitWriter writer(state, sizeof(state));
	writeDouble(writer, m_tickSeconds);
	for (size_t word = 0; word < entity.words.size(); word++) {
		writer.bits(entity.words[word], entity.state.bits()[word]);
	}
	message.bytes(state, writer.byteCount());
	m_session.sendReplication(
			peerId, NetChannel::Reliable, message.data().data(), message.data().size());
}

void ReplicationSystem::conceal(uint32_t peerId, Client& client, uint32_t netId) {
	if (client.views.erase(netId) == 0) return;
	// A player who has just returned displays nothing yet.
	if (client.link != m_session.linkNumber(peerId)) return;
	client.structure++;
	ByteWriter message;
	message.u8(static_cast<uint8_t>(Message::Despawn));
	message.u32(netId);
	m_session.sendReplication(
			peerId, NetChannel::Reliable, message.data().data(), message.data().size());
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
		View* view;
	};
	std::vector<Candidate> candidates;
	for (auto& [netId, view] : client.views) {
		if (view.entity->lastChange <= view.sent) continue;
		// Waiting raises priority, so a full link still updates everything in turn.
		view.priority += view.entity->ownerPeerId == peerId ? kOwnerPriority : 1.0f;
		candidates.push_back({netId, &view});
	}
	std::sort(candidates.begin(), candidates.end(),
			[](const Candidate& left, const Candidate& right) {
				if (left.view->priority != right.view->priority) {
					return left.view->priority > right.view->priority;
				}
				return left.netId < right.netId;  // the same order on every platform
			});

	size_t budget = m_session.unreliableBudget(peerId, nowSeconds);
	auto next = candidates.begin();
	for (int count = 0; count < kMaxDatagramsPerTick && budget > 0 && next != candidates.end();
			count++) {
		uint8_t buffer[NetSession::kMaxUnreliable];
		BitWriter writer(buffer, sizeof(buffer));
		writer.bits(static_cast<uint32_t>(Message::Updates), 8);
		writer.bits(m_tick, 32);
		writer.bits(client.structure, 32);
		writeDouble(writer, m_tickSeconds);
		Datagram datagram{m_tick, {}};
		while (next != candidates.end() &&
				writeUpdate(writer, next->netId, *next->view->entity, *next->view)) {
			next->view->sent = m_tick;
			next->view->priority = 0.0f;
			datagram.netIds.push_back(next->netId);
			++next;
		}
		m_totals.datagrams++;
		m_totals.updates += datagram.netIds.size();
		const uint32_t tag = m_nextTag;
		m_nextTag = m_nextTag % NetSession::kMaxTag + 1;
		client.inFlight[tag] = std::move(datagram);
		m_session.sendReplication(peerId, NetChannel::Unreliable, buffer, writer.byteCount(), tag);
		budget -= std::min(budget, writer.byteCount());
	}
}

// -------------------------------------------------------------------- rewind

double ReplicationSystem::viewSeconds(uint32_t peerId) const {
	const double now = m_session.serverSeconds();
	const auto client = m_clients.find(peerId);
	const std::optional<NetStats> link = m_session.stats(peerId);
	if (client == m_clients.end() || !link) return now;
	const ServerSettings& settings = m_session.settings();
	const double expected = now - link->rttSeconds - settings.interpolationDelay;
	double seen = client->second.viewSeconds.value_or(expected);
	if (m_steering != nullptr && m_steering->ownerPeerId == peerId) {
		// The input at hand is older than the newest one, which the report describes.
		seen -= (m_steering->newestInput - m_steering->inputs.lastTaken()) * double(m_fixedDelta);
	}
	seen = std::clamp(seen, expected - kViewTolerance, expected + kViewTolerance);
	return std::clamp(seen, now - settings.maxRewind, now);
}

void ReplicationSystem::beginRewind(uint32_t peerId) {
	if (m_rewinding) throw std::logic_error("ReplicationSystem: rewind() within rewind()");
	m_rewinding = true;
	if (m_session.role() != NetRole::Host || m_clients.count(peerId) == 0) return;
	const double seconds = viewSeconds(peerId);
	try {
		for (const auto& [netId, entity] : m_hosted) {
			if (entity.ownerPeerId == peerId) continue;	 // seen without delay
			NetPose then;
			NetPose latest;
			if (!entity.past.sample(seconds, then) ||
					!EntityState::decodePose(entity.words, latest) ||
					(then.position == latest.position && then.rotation == latest.rotation)) {
				continue;
			}
			PhysicsWorld* world = nullptr;
			const Component* collider = findCollider(entity.state.object(), world);
			if (collider == nullptr) continue;
			Displaced displaced{netId, collider, then.position, then.rotation};
			world->_displace(*collider, displaced.position, displaced.rotation);
			m_displaced.push_back(displaced);
		}
	} catch (...) {
		endRewind();
		throw;
	}
}

void ReplicationSystem::endRewind() {
	m_rewinding = false;
	for (Displaced& displaced : m_displaced) {
		// The query may have removed the object.
		WorldObject* object = find(displaced.netId);
		PhysicsWorld* world = nullptr;
		if (object != nullptr && findCollider(*object, world) == displaced.collider) {
			world->_displace(*displaced.collider, displaced.position, displaced.rotation);
		}
	}
	m_displaced.clear();
}

// --------------------------------------------------------------------- input

void ReplicationSystem::beforeStep(float fixedDelta) {
	m_fixedDelta = fixedDelta;
	// Game code runs below and may spawn or remove objects.
	const std::vector<uint32_t> steered = m_steered;
	for (const uint32_t netId : steered) {
		if (const auto hosted = m_hosted.find(netId); hosted != m_hosted.end()) {
			steerHosted(netId, hosted->second, fixedDelta);
		} else if (const auto own = m_mirrored.find(netId); own != m_mirrored.end()) {
			steerMirrored(netId, own->second, fixedDelta);
		}
	}
}

void ReplicationSystem::steerHosted(uint32_t netId, Hosted& entity, float fixedDelta) {
	WorldObject& object = entity.state.object();
	auto* input = findInput(object);
	if (input == nullptr) return;
	const uint32_t owner = entity.ownerPeerId;
	if (owner == kHostPeerId) {
		const std::optional<NetInput> sampled = sampleLocal(netId, *input);
		if (sampled) apply(*input, *sampled, fixedDelta);
		return;
	}
	NetInput taken[InputQueue::kMaxTaken];
	const size_t count = entity.inputs.take(taken);
	if (entity.inputs.starvedSteps() == kAbandonedSteps) {
		auto* character = findComponent<CharacterControllerComponent>(object);
		if (character != nullptr) character->setMoveVelocity(Vector3(0.0f));
	}
	for (size_t index = 0; index < count; index++) {
		bool valid = false;
		m_steering = &entity;
		try {
			valid = apply(*input, taken[index], fixedDelta);
		} catch (const std::exception& error) {
			// One player's input must not end the session of all the others.
			platform::log(platform::LogLevel::Error,
					"Input of peer " + std::to_string(owner) + " failed: " + error.what());
		}
		m_steering = nullptr;
		if (!valid) {
			m_session.kick(owner, "invalid input");
			return;
		}
		if (m_hosted.count(netId) == 0) return;	 // its own input removed it
	}
}

std::optional<NetInput> ReplicationSystem::sampleLocal(
		uint32_t netId, NetworkInputSource& source) {
	if (SessionReplay* recording = m_session.replaying()) {
		const std::optional<RecordedInput> recorded = recording->takeInput(netId);
		if (!recorded || recorded->bytes.size() > NetInput::kMaxBytes) return std::nullopt;
		NetInput input;
		input.bitCount = recorded->bitCount;
		std::copy(recorded->bytes.begin(), recorded->bytes.end(), input.bytes.begin());
		return input;
	}
	const std::optional<NetInput> input = sample(source);
	if (input) m_session._recordInput(netId, input->bytes.data(), input->bitCount);
	return input;
}

void ReplicationSystem::steerMirrored(uint32_t netId, Mirrored& entity, float fixedDelta) {
	WorldObject& object = entity.state.object();
	auto* input = findInput(object);
	if (input == nullptr) return;
	const std::optional<NetInput> sampled = sampleLocal(netId, *input);
	if (!sampled) return;
	entity.prediction->begin(*sampled);
	// Without a character nothing could undo a wrong guess, so the host decides.
	if (findComponent<CharacterControllerComponent>(object) != nullptr) {
		apply(*input, *sampled, fixedDelta);
	}
}

void ReplicationSystem::afterStep() {
	for (const uint32_t netId : m_steered) {
		const auto entry = m_mirrored.find(netId);
		if (entry == m_mirrored.end()) continue;
		Mirrored& entity = entry->second;
		auto* character = findComponent<CharacterControllerComponent>(entity.state.object());
		if (character != nullptr) entity.prediction->finish(*character, m_fixedDelta);
	}
}

void ReplicationSystem::sendInputs() {
	for (const uint32_t netId : m_steered) {
		const auto entry = m_mirrored.find(netId);
		if (entry == m_mirrored.end()) continue;
		const auto& pending = entry->second.prediction->pending();
		if (pending.empty()) continue;
		const size_t count = std::min(pending.size(), kInputsPerDatagram);
		uint8_t buffer[NetSession::kMaxUnreliable];
		BitWriter writer(buffer, sizeof(buffer));
		writer.bits(static_cast<uint32_t>(Message::Inputs), 8);
		writer.varU32(netId);
		writer.bits(pending.back().sequence, 32);
		writeDouble(writer, m_shownSeconds);
		writer.bits(static_cast<uint32_t>(count - 1), kInputCountBits);
		NetInput previous;
		for (auto step = pending.end() - static_cast<std::ptrdiff_t>(count); step != pending.end();
				++step) {
			const bool repeated = step->input == previous;
			writer.boolean(repeated);
			if (repeated) continue;
			writer.bits(step->input.bitCount, kInputSizeBits);
			BitReader reader(step->input.bytes.data(), step->input.bytes.size());
			copyBits(reader, writer, step->input.bitCount);
			previous = step->input;
		}
		m_session.sendReplication(kHostPeerId, NetChannel::Unreliable, buffer, writer.byteCount());
	}
}

bool ReplicationSystem::receiveInputs(uint32_t peerId, const uint8_t* data, size_t size) {
	BitReader reader(data, size);
	uint32_t netId = 0;
	uint32_t newest = 0;
	uint32_t count = 0;
	double viewSeconds = 0.0;
	if (!reader.varU32(netId) || !reader.bits(newest, 32) || !readDouble(reader, viewSeconds) ||
			!reader.bits(count, kInputCountBits) || newest <= count) {
		return false;
	}
	const auto entry = m_hosted.find(netId);
	// An object despawned meanwhile, or somebody else's: not theirs to steer.
	const bool allowed = entry != m_hosted.end() && entry->second.ownerPeerId == peerId;
	NetInput input;
	for (uint32_t behind = count + 1; behind-- > 0;) {
		bool repeated = false;
		if (!reader.boolean(repeated)) return false;
		if (!repeated) {
			uint32_t bitCount = 0;
			input = NetInput();
			BitWriter writer(input.bytes.data(), input.bytes.size());
			if (!reader.bits(bitCount, kInputSizeBits) || bitCount > NetInput::kMaxBytes * 8 ||
					!copyBits(reader, writer, bitCount)) {
				return false;
			}
			input.bitCount = static_cast<uint16_t>(bitCount);
		}
		if (allowed) entry->second.inputs.push(newest - behind, input);
	}
	const auto client = m_clients.find(peerId);
	if (allowed && client != m_clients.end() && newest > entry->second.newestInput) {
		entry->second.newestInput = newest;
		client->second.viewSeconds = viewSeconds;
	}
	return reader.exhausted();
}

void ReplicationSystem::sendResult(uint32_t peerId, uint32_t netId, Hosted& entity) {
	const std::pair<uint32_t, uint32_t> progress{
			entity.inputs.lastTaken(), entity.inputs.starvedSteps()};
	if (progress.first == 0 || progress == entity.reported) return;
	entity.reported = progress;
	uint8_t buffer[NetSession::kMaxUnreliable];
	BitWriter writer(buffer, sizeof(buffer));
	writer.bits(static_cast<uint32_t>(Message::Result), 8);
	writer.varU32(netId);
	writer.bits(m_tick, 32);
	writer.bits(progress.first, 32);
	const auto* character = findComponent<CharacterControllerComponent>(entity.state.object());
	writer.boolean(character != nullptr);
	if (character != nullptr) writeState(writer, character->saveState());
	m_session.sendReplication(peerId, NetChannel::Unreliable, buffer, writer.byteCount());
}

bool ReplicationSystem::receiveResult(const uint8_t* data, size_t size) {
	BitReader reader(data, size);
	uint32_t netId = 0;
	uint32_t tick = 0;
	uint32_t sequence = 0;
	bool hasState = false;
	CharacterState state;
	if (!reader.varU32(netId) || !reader.bits(tick, 32) || !reader.bits(sequence, 32) ||
			!reader.boolean(hasState) || (hasState && !readState(reader, state)) ||
			!reader.exhausted()) {
		return false;
	}
	const auto entry = m_mirrored.find(netId);
	if (entry == m_mirrored.end() || !entry->second.prediction) return true;
	Mirrored& entity = entry->second;
	if (tick <= entity.confirmedTick) return true;	// overtaken by a newer result
	entity.confirmedTick = tick;
	WorldObject& object = entity.state.object();
	auto* character = findComponent<CharacterControllerComponent>(object);
	auto* input = findInput(object);
	if (!hasState || character == nullptr || input == nullptr) {
		entity.prediction->acknowledge(sequence);
	} else if (entity.prediction->reconcile(sequence, state, *input, *character, m_fixedDelta)) {
		m_corrections++;
	}
	return true;
}

// -------------------------------------------------------------------- client

std::string ReplicationSystem::receive(uint32_t peerId, const uint8_t* data, size_t size) {
	followSession();
	if (size > 0 && data[0] == static_cast<uint8_t>(Message::Call)) {
		return m_callPort == nullptr ? "unknown remote call"
									 : m_callPort->receiveCall(peerId, data + 1, size - 1);
	}
	if (size > 0 && data[0] == static_cast<uint8_t>(Message::Level)) {
		return m_levelHandler ? m_levelHandler(peerId, data + 1, size - 1) : "unknown level";
	}
	if (m_session.role() == NetRole::Client) return receiveFromHost(data, size);
	const bool valid = size > 0 && data[0] == static_cast<uint8_t>(Message::Inputs) &&
					   receiveInputs(peerId, data + 1, size - 1);
	return valid ? "" : "invalid input";
}

std::string ReplicationSystem::receiveFromHost(const uint8_t* data, size_t size) {
	const std::string malformed = "invalid replication data";
	if (size == 0) return malformed;
	switch (static_cast<Message>(data[0])) {
		case Message::Updates:
			return receiveUpdates(data + 1, size - 1) ? "" : malformed;
		case Message::Spawn:
			return receiveSpawn(data + 1, size - 1);
		case Message::Despawn:
			return receiveDespawn(data + 1, size - 1) ? "" : malformed;
		case Message::Result:
			return receiveResult(data + 1, size - 1) ? "" : malformed;
		case Message::Inputs:
		case Message::Call:
		case Message::Level:
			break;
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
			!header.u32(tick) || m_mirrored.count(netId) != 0) {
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
	if (!readDouble(reader, tickSeconds)) return malformed;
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
	const bool locallyOwned = owner == m_session.localPeerId();
	const bool steered = findInput(*object) != nullptr;
	followHost(*object, steered && locallyOwned);
	if (steered && locallyOwned) {
		entity.prediction = std::make_unique<PredictedMotion>();
		m_steered.push_back(netId);
	}
	entity.motion.push(tickSeconds, pose);
	entity.tick = tick;

	auto identity = _own_mk<NetworkIdentityComponent>(*this, netId, owner, false, locallyOwned);
	entity.identity = identity.get();
	object->addComponent(std::move(identity));
	m_mirrored.emplace(netId, std::move(entity));
	const bool valid = advanceStructure();
	// Last, because init() may run game code that removes the object again.
	m_scene->addChild(std::move(object));
	return valid ? "" : malformed;
}

bool ReplicationSystem::receiveDespawn(const uint8_t* data, size_t size) {
	ByteReader reader(data, size);
	uint32_t netId = 0;
	if (!reader.u32(netId) || !reader.exhausted()) return false;
	const auto entry = m_mirrored.find(netId);
	if (entry != m_mirrored.end()) removeFromScene(entry->second.state.object());
	return advanceStructure();
}

bool ReplicationSystem::advanceStructure() {
	m_structure++;
	const auto waiting = std::stable_partition(m_early.begin(), m_early.end(),
			[this](const EarlyUpdates& updates) { return updates.structure > m_structure; });
	std::vector<EarlyUpdates> due(
			std::make_move_iterator(waiting), std::make_move_iterator(m_early.end()));
	m_early.erase(waiting, m_early.end());
	return std::all_of(due.begin(), due.end(), [this](const EarlyUpdates& updates) {
		return receiveUpdates(updates.bytes.data(), updates.bytes.size());
	});
}

bool ReplicationSystem::receiveUpdates(const uint8_t* data, size_t size) {
	BitReader reader(data, size);
	uint32_t tick = 0;
	uint32_t structure = 0;
	double tickSeconds = 0.0;
	if (!reader.bits(tick, 32) || !reader.bits(structure, 32) || !readDouble(reader, tickSeconds)) {
		return false;
	}
	if (structure > m_structure) {
		// The host counts this as delivered and will not repeat the values.
		if (m_early.size() == kMaxEarlyUpdates) return false;
		m_early.push_back({structure, std::vector<uint8_t>(data, data + size)});
		return true;
	}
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
		} else if (!skipBits(reader, length)) {
			return false;  // despawned since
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
	if (tick <= entity.tick) return true;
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

std::optional<double> ReplicationSystem::_shownSeconds(uint32_t netId) const {
	if (m_session.role() != NetRole::Client) return m_session.serverSeconds();
	if (!m_session.clock().synchronized()) return std::nullopt;
	const auto entry = m_mirrored.find(netId);
	const bool predicted = entry != m_mirrored.end() && entry->second.prediction != nullptr;
	return predicted ? m_session.serverSeconds() : m_shownSeconds;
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
		entity.motion.discardBefore(m_shownSeconds);
		if (!entity.motion.sample(m_shownSeconds, pose)) continue;
		WorldObject& object = entity.state.object();
		if (entity.prediction && findComponent<CharacterControllerComponent>(object) != nullptr) {
			pose.position = object.getWorldPosition();
			pose.rotation = object.getWorldRotation();
		}
		applyPose(object, pose);
	}
}

}  // namespace bird
