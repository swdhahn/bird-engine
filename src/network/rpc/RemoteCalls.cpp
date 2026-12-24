#include "RemoteCalls.h"

#include <cmath>
#include <exception>
#include <iterator>
#include <stdexcept>

#include "../../platform/Log.h"
#include "../../scene/WorldObject.h"
#include "../replication/NetworkIdentityComponent.h"
#include "../wire/NetBuffer.h"

namespace bird {
namespace {

/** Calls a client may save up. */
constexpr double kClientBurstSeconds = 1.0;
/**
 * More than a client's own limit, since a repaired loss delivers calls in a
 * lump: an honest client must never exceed what the host accepts.
 */
constexpr double kHostBurstSeconds = 3.0;
/** Tolerates a client whose clock runs slightly fast. */
constexpr double kHostRateMargin = 1.05;

uint32_t hashName(const std::string& name) {
	uint32_t hash = 2166136261u;
	for (const char character : name) {
		hash = (hash ^ static_cast<unsigned char>(character)) * 16777619u;
	}
	return hash;
}

bool permits(
		const CallOptions& options, const NetworkIdentityComponent* identity, uint32_t caller) {
	return options.openToEveryone || (identity != nullptr && identity->getOwnerPeerId() == caller);
}

/** The arguments: everything that follows the header. */
struct ArgumentBytes {
	ArgumentBytes(const uint8_t* message, size_t size, const ByteReader& header)
		: data(message + (size - header.remaining())), size(header.remaining()) {}
	const uint8_t* data;
	size_t size;
};

}  // namespace

RemoteCalls::RemoteCalls(NetSession& session, ReplicationSystem& replication)
	: m_session(session), m_replication(replication) {
	m_replication._setCallPort(this);
}

RemoteCalls::~RemoteCalls() {
	m_replication._setCallPort(nullptr);
}

void RemoteCalls::add(const std::string& name, const CallOptions& options,
		std::type_index arguments, Decoder decode) {
	if (name.empty()) throw std::invalid_argument("RemoteCalls: a call needs a name");
	if (!(options.callsPerSecond > 0.0f) || !std::isfinite(options.callsPerSecond)) {
		throw std::invalid_argument("RemoteCalls: '" + name + "' has an invalid rate");
	}
	const auto [entry, added] = m_declarations.try_emplace(
			hashName(name), Declaration{name, options, arguments, std::move(decode)});
	if (!added) {
		throw std::invalid_argument(
				"RemoteCalls: '" + name + "' clashes with '" + entry->second.name + "'");
	}
}

bool RemoteCalls::send(const std::string& name, std::type_index arguments, WorldObject* object,
		const uint8_t* data, size_t size) {
	followSession();
	const uint32_t id = hashName(name);
	const auto entry = m_declarations.find(id);
	if (entry == m_declarations.end() || entry->second.name != name ||
			entry->second.arguments != arguments) {
		throw std::invalid_argument(
				"RemoteCalls: '" + name + "' is not declared with these arguments");
	}
	const Declaration& declaration = entry->second;
	const NetworkIdentityComponent* identity = object == nullptr ? nullptr : NetworkIdentityComponent::find(*object);
	if (object != nullptr &&
			(identity == nullptr || m_replication.find(identity->getNetId()) != object)) {
		throw std::invalid_argument("RemoteCalls: the object was not spawned for the session");
	}
	if (object == nullptr && declaration.options.target == CallTarget::Owner) {
		throw std::logic_error("RemoteCalls: '" + name + "' needs an object with an owner");
	}
	const uint32_t netId = identity == nullptr ? 0 : identity->getNetId();

	if (m_session.role() == NetRole::Client) {
		if (!m_session.active()) return false;
		const uint32_t self = m_session.localPeerId();
		if (!permits(declaration.options, identity, self)) {
			throw std::logic_error("RemoteCalls: this player may not call '" + name + "' here");
		}
		CallLimiter& limiter =
				m_limiters.try_emplace(self, CallLimiter(kClientBurstSeconds)).first->second;
		if (!limiter.admit(id, declaration.options.callsPerSecond, m_session.lastPollSeconds())) {
			return false;
		}
		enqueue(kHostPeerId, id, declaration, self, netId, data, size);
		return true;
	}

	BitReader reader(data, size);
	const Invocation invocation = declaration.decode(reader);
	if (!invocation) {
		throw std::invalid_argument("RemoteCalls: '" + name + "' cannot read its own arguments");
	}
	distribute(id, declaration, kHostPeerId, netId, data, size, invocation);
	return true;
}

void RemoteCalls::distribute(uint32_t id, const Declaration& declaration, uint32_t caller,
		uint32_t netId, const uint8_t* data, size_t size, const Invocation& invocation) {
	WorldObject* object = netId == 0 ? nullptr : m_replication.find(netId);
	const CallTarget target = declaration.options.target;
	bool here = target != CallTarget::Owner;
	if (target == CallTarget::Owner) {
		const uint32_t owner = NetworkIdentityComponent::find(*object)->getOwnerPeerId();
		here = owner == kHostPeerId;
		if (!here) enqueue(owner, id, declaration, caller, netId, data, size);
	} else if (target == CallTarget::Everyone) {
		for (const auto& [peerId, name] : m_session.roster()) {
			if (peerId != kHostPeerId) enqueue(peerId, id, declaration, caller, netId, data, size);
		}
	}
	// Last, because the handler may remove the object or make further calls.
	if (here) invocation(RemoteCall{caller, object});
}

void RemoteCalls::enqueue(uint32_t recipient, uint32_t id, const Declaration& declaration,
		uint32_t caller, uint32_t netId, const uint8_t* data, size_t size) {
	ByteWriter message;
	message.reserve(12 + size);
	message.u32(id);
	message.u32(netId);
	// A client states no caller: the host knows who sent the message.
	if (m_session.role() == NetRole::Host) message.u32(caller);
	message.bytes(data, size);
	m_waiting.push_back({recipient, netId, declaration.options.channel, message.take()});
}

bool RemoteCalls::reaches(const Waiting& call) const {
	return call.netId == 0 || m_session.role() != NetRole::Host ||
		   m_replication._knows(call.recipient, call.netId);
}

void RemoteCalls::flush() {
	followSession();
	std::vector<Waiting> waiting;
	waiting.swap(m_waiting);
	for (const Waiting& call : waiting) {
		if (!reaches(call)) continue;
		m_replication._sendCall(
				call.recipient, call.channel, call.message.data(), call.message.size());
	}
	if (m_session.role() != NetRole::Host) return;
	for (auto limiter = m_limiters.begin(); limiter != m_limiters.end();) {
		const bool present = m_session.roster().count(limiter->first) != 0;
		limiter = present ? std::next(limiter) : m_limiters.erase(limiter);
	}
}

void RemoteCalls::beforeDespawn(uint32_t netId) {
	// Calls upon the object must arrive while it still exists elsewhere.
	std::vector<Waiting> others;
	for (Waiting& call : m_waiting) {
		if (call.netId == netId) {
			if (!reaches(call)) continue;
			m_replication._sendCall(
					call.recipient, call.channel, call.message.data(), call.message.size());
		} else {
			others.push_back(std::move(call));
		}
	}
	m_waiting = std::move(others);
}

void RemoteCalls::followSession() {
	if (m_session.epoch() == m_sessionEpoch) return;
	m_sessionEpoch = m_session.epoch();
	m_waiting.clear();
	m_limiters.clear();
}

std::string RemoteCalls::receiveCall(uint32_t peerId, const uint8_t* data, size_t size) {
	followSession();
	return m_session.role() == NetRole::Host ? receiveFromClient(peerId, data, size)
											 : receiveFromHost(data, size);
}

std::string RemoteCalls::receiveFromClient(uint32_t peerId, const uint8_t* data, size_t size) {
	const std::string invalid = "invalid remote call";
	ByteReader header(data, size);
	uint32_t id = 0;
	if (!header.u32(id)) return invalid;
	const auto entry = m_declarations.find(id);
	if (entry == m_declarations.end()) return "unknown remote call";
	const Declaration& declaration = entry->second;

	// Before anything costly, so that a flood stays cheap.
	CallLimiter& limiter =
			m_limiters.try_emplace(peerId, CallLimiter(kHostBurstSeconds)).first->second;
	const double rate = declaration.options.callsPerSecond * kHostRateMargin;
	if (!limiter.admit(id, rate, m_session.lastPollSeconds())) {
		return limiter.flooding() ? "too many remote calls" : "";
	}

	uint32_t netId = 0;
	if (!header.u32(netId) || header.remaining() > kMaxArgumentBytes) return invalid;
	const ArgumentBytes arguments(data, size, header);
	WorldObject* object = netId == 0 ? nullptr : m_replication.find(netId);
	if (netId != 0 && (object == nullptr || !m_replication._knows(peerId, netId))) {
		// Despawned or out of view since the call was made, unless it never existed.
		return m_replication._wasSpawned(netId) ? "" : invalid;
	}
	const NetworkIdentityComponent* identity = object == nullptr ? nullptr : NetworkIdentityComponent::find(*object);
	if (!permits(declaration.options, identity, peerId) ||
			(identity == nullptr && declaration.options.target == CallTarget::Owner)) {
		return "forbidden remote call";
	}
	try {
		BitReader reader(arguments.data, arguments.size);
		const Invocation invocation = declaration.decode(reader);
		if (!invocation) return invalid;
		distribute(id, declaration, peerId, netId, arguments.data, arguments.size, invocation);
	} catch (const std::exception& error) {
		// One player's call must not end the session of all the others.
		platform::log(platform::LogLevel::Error, "Remote call '" + declaration.name +
														 "' from peer " + std::to_string(peerId) +
														 " failed: " + error.what());
		return "failed remote call";
	}
	return "";
}

std::string RemoteCalls::receiveFromHost(const uint8_t* data, size_t size) {
	const std::string invalid = "invalid remote call";
	ByteReader header(data, size);
	uint32_t id = 0;
	uint32_t netId = 0;
	uint32_t caller = 0;
	if (!header.u32(id) || !header.u32(netId) || !header.u32(caller) ||
			header.remaining() > kMaxArgumentBytes) {
		return invalid;
	}
	const ArgumentBytes arguments(data, size, header);
	const auto entry = m_declarations.find(id);
	if (entry == m_declarations.end()) return "unknown remote call";
	if (entry->second.options.target == CallTarget::Host) return invalid;
	BitReader reader(arguments.data, arguments.size);
	const Invocation invocation = entry->second.decode(reader);
	if (!invocation) return invalid;
	WorldObject* object = netId == 0 ? nullptr : m_replication.find(netId);
	if (netId != 0 && object == nullptr) return "";	 // not here yet, or no longer
	invocation(RemoteCall{caller, object});
	return "";
}

}  // namespace bird
