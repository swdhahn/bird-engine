#ifndef BIRD_NETWORK_RPC_REMOTECALLS_H
#define BIRD_NETWORK_RPC_REMOTECALLS_H

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <typeindex>
#include <utility>
#include <vector>

#include "../replication/ReplicationSystem.h"
#include "../session/NetSession.h"
#include "../wire/BitBuffer.h"
#include "CallLimiter.h"

namespace bird {

/** Where a remote call runs. */
enum class CallTarget : uint8_t {
	/** On the host only. */
	Host,
	/** On the machine of the player who owns the object. */
	Owner,
	/** On the host and on every client, the caller included. */
	Everyone,
};

struct CallOptions {
	CallTarget target = CallTarget::Host;
	/** Unreliable suits frequent cosmetic calls: a lost one is not repeated. */
	NetChannel channel = NetChannel::Reliable;
	/**
	 * Lets every player call upon any object, or upon none. Otherwise a player
	 * may call only upon objects that player owns. The host always may.
	 */
	bool openToEveryone = false;
	/** Sustained rate allowed to each player. Does not bind the host. */
	float callsPerSecond = 10.0f;
};

/** Circumstances of a call that is running. */
struct RemoteCall {
	/** Player who made the call, as established by the host. */
	uint32_t caller = kHostPeerId;
	/** Object called upon; null for a call without one. */
	WorldObject* object = nullptr;
};

/** Arguments of a call that has none. */
struct NoArguments {
	void write(BitWriter&) const {}
	bool read(BitReader&) {
		return true;
	}
};

/**
 * Named functions that machines of a session run on one another.
 *
 * Clients talk to the host alone. The host checks that a call is declared,
 * within its rate, permitted on its object, and well formed; only then does it
 * run or forward the call. A client that breaks these rules is removed, except
 * that calls above the rate are dropped until they amount to flooding. The
 * same checks run in call(), so an honest game never sends an offending call.
 *
 * What a permitted call means remains for the handler to judge: whether the
 * target is in range, or the weapon loaded. To judge a call before others see
 * it, target the host, and let its handler make a second call to Everyone.
 *
 * Declare the same calls on every machine before the session begins.
 */
class RemoteCalls : private ReplicationSystem::CallPort {
   public:
	/** Largest encoded arguments, in bytes. */
	static constexpr size_t kMaxArgumentBytes = 1024;

	/** Both must outlive this object. */
	RemoteCalls(NetSession& session, ReplicationSystem& replication);
	~RemoteCalls() override;

	RemoteCalls(const RemoteCalls&) = delete;
	RemoteCalls& operator=(const RemoteCalls&) = delete;

	/**
	 * Declares a call.
	 * @tparam Arguments Default-constructible, with `void write(BitWriter&) const`
	 *         and `bool read(BitReader&)`. read() handles data from strangers: it
	 *         must return false for any value that write() cannot produce.
	 * @param name Unique name.
	 * @param handler Runs on the target machines, on the main thread.
	 * @param prototype Copied before each read(), for arguments that carry their own types.
	 * @throws std::invalid_argument for an empty or taken name, a rate that is
	 *         not positive and finite, or an empty handler.
	 */
	template <typename Arguments>
	void declare(const std::string& name, const CallOptions& options,
			std::function<void(const RemoteCall&, const Arguments&)> handler,
			const Arguments& prototype = Arguments()) {
		if (!handler) throw std::invalid_argument("RemoteCalls: '" + name + "' has no handler");
		add(name, options, typeid(Arguments),
				[handler = std::move(handler), prototype](BitReader& reader) -> Invocation {
					Arguments arguments = prototype;
					if (!arguments.read(reader) || !reader.exhausted()) return {};
					return [&handler, arguments = std::move(arguments)](
								   const RemoteCall& call) { handler(call, arguments); };
				});
	}

	/**
	 * Makes a call. Runs at once when this machine is the host and a target;
	 * otherwise it leaves with the next network tick. Offline, this machine
	 * acts as the host.
	 * @param object Spawned object to call upon, or null for none.
	 * @return False when the call was dropped: above its rate, or not in a session.
	 * @throws std::invalid_argument when the call is not declared with these
	 *         argument types, or the object was not spawned by ReplicationSystem.
	 * @throws std::logic_error when this player may not call upon the object, or
	 *         the call needs one.
	 * @throws std::length_error when the arguments exceed kMaxArgumentBytes.
	 */
	template <typename Arguments = NoArguments>
	bool call(const std::string& name, WorldObject* object = nullptr,
			const Arguments& arguments = Arguments()) {
		uint8_t buffer[kMaxArgumentBytes];
		BitWriter writer(buffer, sizeof(buffer));
		arguments.write(writer);
		if (writer.overflowed()) {
			throw std::length_error("RemoteCalls: arguments of '" + name + "' are too large");
		}
		return send(name, typeid(Arguments), object, buffer, writer.byteCount());
	}

	/** Queues waiting calls. Call after ReplicationSystem::replicate(). */
	void flush();

   private:
	using Invocation = std::function<void(const RemoteCall&)>;
	/** Checks the arguments. Returns nothing when they are malformed. */
	using Decoder = std::function<Invocation(BitReader&)>;

	struct Declaration {
		std::string name;
		CallOptions options;
		std::type_index arguments;
		Decoder decode;
	};
	struct Waiting {
		uint32_t recipient = 0;
		uint32_t netId = 0;
		NetChannel channel = NetChannel::Reliable;
		std::vector<uint8_t> message;
	};

	void add(const std::string& name, const CallOptions& options, std::type_index arguments,
			Decoder decode);
	bool send(const std::string& name, std::type_index arguments, WorldObject* object,
			const uint8_t* data, size_t size);
	/** Forgets the calls and rates of a session that is over. */
	void followSession();
	/** Host: runs a checked call here, forwards it, or both. */
	void distribute(uint32_t id, const Declaration& declaration, uint32_t caller, uint32_t netId,
			const uint8_t* data, size_t size, const Invocation& invocation);
	/** False when the recipient does not have the object called upon. */
	bool reaches(const Waiting& call) const;
	void enqueue(uint32_t recipient, uint32_t id, const Declaration& declaration, uint32_t caller,
			uint32_t netId, const uint8_t* data, size_t size);

	std::string receiveCall(uint32_t peerId, const uint8_t* data, size_t size) override;
	void beforeDespawn(uint32_t netId) override;
	std::string receiveFromClient(uint32_t peerId, const uint8_t* data, size_t size);
	std::string receiveFromHost(const uint8_t* data, size_t size);

	NetSession& m_session;
	ReplicationSystem& m_replication;
	std::map<uint32_t, Declaration> m_declarations;	 // by hash of the name
	std::vector<Waiting> m_waiting;
	std::map<uint32_t, CallLimiter> m_limiters;	 // by caller
	uint32_t m_sessionEpoch = 0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_RPC_REMOTECALLS_H
