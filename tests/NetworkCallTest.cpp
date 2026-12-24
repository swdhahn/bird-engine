#include <gtest/gtest.h>

#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "events/EventBus.h"
#include "network/NetworkSystem.h"
#include "network/rpc/CallLimiter.h"
#include "network/rpc/RemoteCalls.h"
#include "network/socket/MemoryHub.h"
#include "network/socket/NetSimulator.h"
#include "network/wire/NetBuffer.h"
#include "network/wire/Quantize.h"
#include "scene/Scene.h"
#include "serialization/PrefabManager.h"

using namespace bird;

namespace {

/** A strength from 0 to 10. */
struct Strength {
	float value = 0.0f;
	void write(BitWriter& writer) const {
		range().write(writer, value);
	}
	bool read(BitReader& reader) {
		return range().read(reader, value);
	}
	static const QuantizedRange& range() {
		static const QuantizedRange made(0.0f, 10.0f, 1.0f);
		return made;
	}
};

/** Arguments whose decoder misbehaves on demand. */
struct Trap {
	bool sprung = false;
	void write(BitWriter& writer) const {
		writer.boolean(sprung);
	}
	bool read(BitReader& reader) {
		if (!reader.boolean(sprung)) return false;
		if (sprung) throw std::runtime_error("decoder bug");
		return true;
	}
};

struct Oversized {
	void write(BitWriter& writer) const {
		for (size_t byte = 0; byte <= RemoteCalls::kMaxArgumentBytes; byte++) writer.bits(1, 8);
	}
	bool read(BitReader&) {
		return true;
	}
};

using Log = std::vector<std::string>;

struct Machine {
	Machine(MemoryHub& hub, const NetConditions& conditions, uint32_t seed)
		: plug(hub.open()), socket(*plug, conditions, seed), system(events, socket) {
		scene.init(nullptr);
		system.replication().setScene(&scene);
		events.subscribe("net.disconnected",
				[this](const EventPayload& payload) { ending = payload.getString("reason"); });
		CallOptions options;
		declare("host", options);
		options.target = CallTarget::Owner;
		declare("owner", options);
		options.target = CallTarget::Everyone;
		declare("everyone", options);
		options.openToEveryone = true;
		declare("shout", options);
		options.channel = NetChannel::Unreliable;
		options.callsPerSecond = 30.0f;
		declare("spark", options);
		CallOptions risky;
		risky.openToEveryone = true;
		system.calls().declare<Trap>("trap", risky, [](const RemoteCall&, const Trap&) {});
		system.calls().declare<NoArguments>(
				"throw", risky, [](const RemoteCall&, const NoArguments&) {
					throw std::runtime_error("handler bug");
				});
		system.calls().declare<Oversized>(
				"huge", risky, [](const RemoteCall&, const Oversized&) {});
	}

	void declare(const std::string& name, const CallOptions& options) {
		system.calls().declare<Strength>(
				name, options, [this, name](const RemoteCall& call, const Strength& strength) {
					log.push_back(name + " by " + std::to_string(call.caller) +
								  (call.object != nullptr ? " on object " : " ") +
								  std::to_string(static_cast<int>(strength.value)));
				});
	}
	bool call(const std::string& name, WorldObject* object = nullptr, float strength = 1.0f) {
		return system.calls().call(name, object, Strength{strength});
	}
	NetSession& session() {
		return system.session();
	}

	EventBus events;
	std::unique_ptr<NetSocket> plug;
	NetSimulator socket;
	Scene scene;
	NetworkSystem system;
	std::string ending;
	Log log;
};

/** A host and two clients, with one object owned by the first client. */
class NetCalls : public ::testing::Test {
   protected:
	void SetUp() override {
		PrefabManager::get()->clear();
		WorldObject prop;
		PrefabManager::get()->registerPrefabFromEntity("prop", &prop);
	}
	void TearDown() override {
		machines.clear();
		PrefabManager::get()->clear();
	}

	void start(const NetConditions& conditions = {}) {
		for (uint32_t index = 0; index < 3; index++) {
			machines.push_back(std::make_unique<Machine>(hub, conditions, index + 1));
		}
		host().session().host(ServerSettings());
		for (Machine* client : {&ada(), &bob()}) join(*client);
		ASSERT_EQ(ada().session().localPeerId(), 1u);
		ASSERT_EQ(bob().session().localPeerId(), 2u);
		object = host().system.replication().spawn(
				"prop", WorldVector3(0.0), Quaternion(1.0f, 0.0f, 0.0f, 0.0f), 1);
		run(1.0);
		ASSERT_NE(on(ada()), nullptr);
		ASSERT_NE(on(bob()), nullptr);
	}
	void join(Machine& client) {
		const NetEndpoint address = host().socket.localEndpoint();
		const std::string text = address.toString();
		JoinSettings request;
		request.host = text.substr(1, text.find(']') - 1);
		request.port = address.port;
		client.session().join(request);
		run(3.0);
		ASSERT_TRUE(client.session().active());
	}

	Machine& host() {
		return *machines[0];
	}
	Machine& ada() {
		return *machines[1];
	}
	Machine& bob() {
		return *machines[2];
	}
	/** The shared object as it exists on one machine. */
	WorldObject* on(Machine& machine) {
		return machine.system.replication().find(1);
	}

	template <typename EachFrame>
	void run(double seconds, EachFrame eachFrame) {
		for (const double end = now + seconds; now < end; now += 1.0 / 60.0) {
			for (auto& machine : machines) {
				machine->socket.update(now);
				machine->system.receive(now);
			}
			eachFrame();
			for (auto& machine : machines) {
				machine->events.dispatchQueued();
				machine->system.transmit(now, now);
			}
		}
	}
	void run(double seconds) {
		run(seconds, [] {});
	}

	/** Sends what an unmodified game cannot: a call that skips every local check. */
	void forge(Machine& client, const std::string& name, uint32_t netId,
			const std::vector<uint8_t>& arguments) {
		uint32_t id = 2166136261u;
		for (const char character : name) {
			id = (id ^ static_cast<unsigned char>(character)) * 16777619u;
		}
		ByteWriter message;
		message.u8(5);
		message.u32(id);
		message.u32(netId);
		message.bytes(arguments.data(), arguments.size());
		client.session().sendReplication(
				kHostPeerId, NetChannel::Reliable, message.data().data(), message.data().size());
	}

	MemoryHub hub;
	std::vector<std::unique_ptr<Machine>> machines;
	WorldObject* object = nullptr;
	double now = 1000.0;
};

}  // namespace

TEST_F(NetCalls, ReachTheirTargets) {
	start({0.05, 0.02, 0.1, 0.05});
	EXPECT_TRUE(ada().call("host", on(ada()), 3.0f));
	run(2.0);
	EXPECT_EQ(host().log, Log{"host by 1 on object 3"});
	EXPECT_TRUE(ada().log.empty());

	EXPECT_TRUE(host().call("owner", object, 4.0f));
	run(2.0);
	EXPECT_EQ(ada().log, Log{"owner by 0 on object 4"});
	EXPECT_EQ(host().log.size(), 1u);

	EXPECT_TRUE(ada().call("everyone", on(ada()), 5.0f));
	EXPECT_TRUE(bob().call("shout", nullptr, 6.0f));
	run(2.0);
	for (auto& machine : machines) {
		EXPECT_EQ(std::count(machine->log.begin(), machine->log.end(), "everyone by 1 on object 5"),
				1);
		EXPECT_EQ(std::count(machine->log.begin(), machine->log.end(), "shout by 2 6"), 1);
	}
	EXPECT_EQ(bob().log.size(), 2u);
}

TEST_F(NetCalls, KeepTheirOrderWithSpawnsAndDespawns) {
	start();
	WorldObject* brief = host().system.replication().spawn("prop", WorldVector3(1.0));
	host().call("everyone", brief, 1.0f);
	run(0.2);
	EXPECT_EQ(bob().log, Log{"everyone by 0 on object 1"});
	host().call("everyone", brief, 2.0f);
	host().system.replication().despawn(brief);
	run(0.2);
	EXPECT_EQ(bob().log.back(), "everyone by 0 on object 2");
	EXPECT_EQ(bob().system.replication().count(), 1u);

	// A call upon an object that vanishes meanwhile is nobody's fault.
	ada().call("host", on(ada()));
	host().system.replication().despawn(object);
	run(0.5);
	EXPECT_TRUE(ada().session().active());
	EXPECT_EQ(host().log.size(), 2u);
}

TEST_F(NetCalls, HonestMistakesFailLocally) {
	start();
	EXPECT_THROW(bob().call("host", on(bob())), std::logic_error);	// not the owner
	EXPECT_THROW(bob().call("host"), std::logic_error);				// no object
	EXPECT_THROW(host().call("owner"), std::logic_error);
	EXPECT_THROW(bob().call("missing"), std::invalid_argument);
	EXPECT_THROW(bob().system.calls().call("shout"), std::invalid_argument);  // other arguments
	EXPECT_THROW(bob().system.calls().call("huge", nullptr, Oversized()), std::length_error);
	WorldObject stranger;
	EXPECT_THROW(host().call("host", &stranger), std::invalid_argument);
	EXPECT_THROW(host().declare("host", {}), std::invalid_argument);
	EXPECT_THROW(host().declare("", {}), std::invalid_argument);
	CallOptions never;
	never.callsPerSecond = 0.0f;
	EXPECT_THROW(host().declare("never", never), std::invalid_argument);
	run(0.5);
	EXPECT_TRUE(bob().session().active());

	bob().session().close();
	EXPECT_NO_THROW(bob().call("shout"));  // offline, a machine is its own host
	EXPECT_EQ(bob().log, Log{"shout by 0 1"});
}

TEST_F(NetCalls, ForgeriesRemoveTheirSenderOnly) {
	start();
	const std::vector<uint8_t> valid = {1};
	const struct {
		const char* name;
		uint32_t netId;
		std::vector<uint8_t> arguments;
		const char* reason;
	} forgeries[] = {
			{"host", 1, valid, "forbidden remote call"},  // another player's object
			{"everyone", 1, valid, "forbidden remote call"},
			{"owner", 1, valid, "forbidden remote call"},
			{"host", 0, valid, "forbidden remote call"},
			{"host", 77, valid, "invalid remote call"},	 // never spawned
			{"missing", 0, valid, "unknown remote call"},
			{"shout", 0, {15}, "invalid remote call"},	// strength above 10
			{"shout", 0, {}, "invalid remote call"},
			{"shout", 0, {1, 0}, "invalid remote call"},  // trailing data
			{"shout", 0, {0x11}, "invalid remote call"},  // stray bits
			{"shout", 0, std::vector<uint8_t>(1025), "invalid remote call"},
			{"trap", 0, {1}, "failed remote call"},	 // the decoder throws
			{"throw", 0, {}, "failed remote call"},	 // the handler throws
	};
	for (const auto& forgery : forgeries) {
		if (!bob().session().active()) join(bob());
		forge(bob(), forgery.name, forgery.netId, forgery.arguments);
		run(0.5);
		EXPECT_FALSE(bob().session().active()) << forgery.name;
		EXPECT_EQ(bob().ending, forgery.reason) << forgery.name;
	}
	EXPECT_TRUE(host().log.empty());
	EXPECT_TRUE(ada().log.empty());
	EXPECT_TRUE(ada().session().active());
}

TEST_F(NetCalls, HonestGamesNeverExceedTheRate) {
	start({0.05, 0.1, 0.2, 0.05});
	int accepted = 0;
	run(10.0, [&] { accepted += ada().call("host", on(ada())) ? 1 : 0; });
	run(3.0);
	EXPECT_NEAR(accepted, 110, 3);	// a second's burst, then ten a second
	EXPECT_EQ(host().log.size(), static_cast<size_t>(accepted));
	EXPECT_TRUE(ada().session().active());
}

TEST_F(NetCalls, FloodsAreDroppedThenRemoved) {
	start();
	for (int count = 0; count < 100; count++) forge(ada(), "host", 1, {1});
	run(1.0);
	EXPECT_LE(host().log.size(), 45u);
	EXPECT_TRUE(ada().session().active());
	for (int count = 0; count < 300; count++) forge(ada(), "host", 1, {1});
	run(1.0);
	EXPECT_EQ(ada().ending, "too many remote calls");
	EXPECT_LE(host().log.size(), 60u);
	EXPECT_TRUE(bob().session().active());
}

TEST_F(NetCalls, SurviveDamagedData) {
	start();
	std::mt19937 random(3);
	int endings = 0;
	for (int message = 0; message < 1500; message++) {
		if (!bob().session().active()) {
			endings++;
			join(bob());
		}
		std::vector<uint8_t> bytes(random() % 4);
		for (uint8_t& byte : bytes) byte = static_cast<uint8_t>(random());
		const char* names[] = {"host", "owner", "everyone", "shout", "spark", "trap"};
		forge(bob(), names[random() % 6], random() % 3, bytes);
		run(1.0 / 30.0);
	}
	EXPECT_GT(endings, 300);
	EXPECT_TRUE(ada().session().active());
	for (const std::string& line : host().log) {
		EXPECT_EQ(line.find("by 1"), std::string::npos) << "bob spoke as ada: " << line;
	}
}

TEST(CallLimiter, SeparatesCallsAndForgives) {
	CallLimiter limiter(1.0);
	for (int count = 0; count < 5; count++) EXPECT_TRUE(limiter.admit(1, 5.0, 0.0));
	EXPECT_FALSE(limiter.admit(1, 5.0, 0.0));
	EXPECT_TRUE(limiter.admit(2, 5.0, 0.0));
	EXPECT_TRUE(limiter.admit(1, 5.0, 0.2));
	EXPECT_FALSE(limiter.admit(1, 5.0, 0.2));
	EXPECT_TRUE(limiter.admit(3, 0.5, 0.0)) << "a slow rate still allows one call";
	EXPECT_FALSE(limiter.admit(3, 0.5, 1.0));
	EXPECT_TRUE(limiter.admit(3, 0.5, 2.1));
	EXPECT_FALSE(limiter.flooding());
	for (int count = 0; count < 120; count++) limiter.admit(1, 5.0, 0.2);
	EXPECT_TRUE(limiter.flooding());
}
