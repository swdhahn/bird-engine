#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "LocalPlaytest.h"
#include "events/EventBus.h"
#include "network/NetStatsReport.h"
#include "network/NetworkSystem.h"
#include "network/socket/MemoryHub.h"

using namespace bird;

namespace {

/** Counts datagrams, to observe the transmission rate. */
class CountingSocket : public NetSocket {
   public:
	explicit CountingSocket(std::unique_ptr<NetSocket> inner) : m_inner(std::move(inner)) {}
	bool send(const NetEndpoint& to, const uint8_t* data, size_t size) override {
		sent++;
		return m_inner->send(to, data, size);
	}
	bool receive(NetEndpoint& from, uint8_t* data, size_t capacity, size_t& size) override {
		return m_inner->receive(from, data, capacity, size);
	}
	NetEndpoint localEndpoint() const override {
		return m_inner->localEndpoint();
	}
	int sent = 0;

   private:
	std::unique_ptr<NetSocket> m_inner;
};

struct Machine {
	explicit Machine(MemoryHub& hub) : socket(hub.open()), system(events, socket) {
		const auto record = [this](const char* name, const char* field) {
			events.subscribe(name, [this, name, field](const EventPayload& payload) {
				log.push_back(std::string(name) + ":" + payload.getString(field));
			});
		};
		record("net.connected", "scene");
		record("net.disconnected", "reason");
		record("net.failed", "reason");
		record("net.peer_joined", "name");
		record("net.peer_left", "reason");
	}

	EventBus events;
	CountingSocket socket;
	NetworkSystem system;
	std::vector<std::string> log;
};

struct Pair {
	Pair() : host(hub), client(hub) {
		settings.scene = "arena";
	}

	void join() {
		const std::string text = host.socket.localEndpoint().toString();
		JoinSettings join;
		join.host = text.substr(1, text.find(']') - 1);
		join.port = host.socket.localEndpoint().port;
		join.playerName = "Ada";
		client.system.session().join(join);
	}

	void run(double seconds) {
		for (const double end = now + seconds; now < end; now += 1.0 / 240.0) {
			for (Machine* machine : {&host, &client}) {
				machine->system.receive(now);
				machine->events.dispatchQueued();
				machine->system.transmit(now, now + 100.0);
			}
		}
	}

	MemoryHub hub;
	Machine host;
	Machine client;
	ServerSettings settings;
	double now = 1000.0;
};

using Log = std::vector<std::string>;

}  // namespace

TEST(NetworkSystem, ReportsTheSessionOnTheEventBus) {
	Pair pair;
	pair.host.system.session().host(pair.settings);
	pair.join();
	pair.run(1.0);
	EXPECT_EQ(pair.client.log, Log{"net.connected:arena"});
	EXPECT_EQ(pair.host.log, Log{"net.peer_joined:Ada"});
	EXPECT_NEAR(pair.client.system.session().serverSeconds(), pair.now + 100.0, 0.05);

	pair.host.system.session().close();
	pair.run(0.5);
	EXPECT_EQ(pair.client.log.back(), "net.disconnected:server closed");
}

TEST(NetworkSystem, DistinguishesAFailedJoin) {
	Pair pair;
	pair.settings.gameId = "other";
	pair.host.system.session().host(pair.settings);
	pair.join();
	pair.run(1.0);
	EXPECT_EQ(pair.client.log, Log{"net.failed:different game version"});
	EXPECT_TRUE(pair.host.log.empty());
}

TEST(NetworkSystem, TransmitsAtTheTickRate) {
	Pair pair;
	pair.settings.tickRate = 20.0f;
	pair.host.system.session().host(pair.settings);
	pair.join();
	pair.run(1.0);
	const int before = pair.host.socket.sent;
	const uint8_t byte = 1;
	for (const double end = pair.now + 2.0; pair.now < end;) {
		pair.host.system.session().send(1, NetChannel::Unreliable, &byte, 1);
		pair.run(1.0 / 240.0);
	}
	EXPECT_NEAR(pair.host.socket.sent - before, 40, 2);
}

TEST(NetStatsReport, DescribesEveryRole) {
	EventBus events;
	MemoryHub hub;
	auto socket = hub.open();
	NetworkSystem system(events, *socket);
	NetStatsReport report;
	EXPECT_EQ(report.describe(system.session(), system.replication(), 0.0).front(),
			"Network: offline");
	system.session().host(ServerSettings());
	system.session().setSimulatedConditions({0.05, 0.02, 0.1, 0.0});
	const auto lines = report.describe(system.session(), system.replication(), 1.0);
	ASSERT_EQ(lines.size(), 3u);
	EXPECT_EQ(lines[0], "Host, players: 1, objects: 0");
	EXPECT_EQ(lines[2], "Simulating 50 to 70 ms, 10.0% loss");
	EXPECT_THROW(system.session().setSimulatedConditions({-1.0, 0.0, 0.0, 0.0}),
			std::invalid_argument);
	EXPECT_EQ(system.session().simulatedConditions().latencySeconds, 0.05);
}

TEST(LocalPlaytest, RefusesWhatCannotWork) {
	MemoryHub hub;
	auto socket = hub.open();
	NetSession session(*socket);
	ApplicationConfig config;
	EXPECT_THROW(LocalPlaytest(session, config, 1), std::logic_error) << "nothing to start";
	config.application = "game";
	EXPECT_THROW(LocalPlaytest(session, config, 0), std::invalid_argument);
	EXPECT_THROW(LocalPlaytest(session, config, 9), std::invalid_argument);
	EXPECT_EQ(session.role(), NetRole::Offline);
	ServerSettings settings;
	settings.passwordHash = "any";
	session.host(settings);
	EXPECT_THROW(LocalPlaytest(session, config, 1), std::logic_error);
	EXPECT_EQ(session.role(), NetRole::Host) << "not its session to end";
}

TEST(ServerSettings, ChecksIdentityAndReturn) {
	const ServerSettings ordinary = ServerSettings::fromJson("{}");
	EXPECT_EQ(ordinary.identityProviders, std::vector<std::string>{"device"});
	EXPECT_FALSE(ordinary.allowGuests);
	EXPECT_FALSE(ordinary.whitelist);
	EXPECT_EQ(ordinary.reconnectSeconds, 60.0f);
	const ServerSettings changed = ServerSettings::fromJson(ServerSettings::fromJson(
			R"({"identityProviders": ["device", "steam"], "allowGuests": true,
				"banFile": "b.json", "whitelist": true, "whitelistFile": "w.json",
				"reconnectSeconds": 0})").toJson());
	EXPECT_EQ(changed.identityProviders, (std::vector<std::string>{"device", "steam"}));
	EXPECT_TRUE(changed.allowGuests);
	EXPECT_EQ(changed.banFile, "b.json");
	EXPECT_TRUE(changed.whitelist);
	EXPECT_EQ(changed.whitelistFile, "w.json");
	EXPECT_EQ(changed.reconnectSeconds, 0.0f);
	for (const char* text : {R"({"identityProviders": "device"})", R"({"identityProviders": [1]})",
				 R"({"allowGuests": 1})", R"({"banFile": 1})", R"({"whitelist": "yes"})",
				 R"({"whitelistFile": 1})", R"({"reconnectSeconds": -1})"}) {
		EXPECT_THROW(ServerSettings::fromJson(text), std::invalid_argument) << text;
	}
}

TEST(ServerSettings, AppearsInPublicOnlyOnRequest) {
	const ServerSettings ordinary = ServerSettings::fromJson("{}", 7778);
	EXPECT_FALSE(ordinary.publicListing);
	EXPECT_TRUE(ordinary.directory.empty());
	EXPECT_EQ(ordinary.port, 7778);
	const ServerSettings listed = ServerSettings::fromJson(ServerSettings::fromJson(
			R"({"publicListing": true, "directory": "list.example"})").toJson());
	EXPECT_TRUE(listed.publicListing);
	EXPECT_EQ(listed.directory, "list.example");
	EXPECT_THROW(ServerSettings::fromJson(R"({"publicListing": 1})"), std::invalid_argument);
	EXPECT_THROW(ServerSettings::fromJson(R"({"directory": 1})"), std::invalid_argument);
}

TEST(ServerSettings, ChecksVisibilityAndRewind) {
	const ServerSettings settings =
			ServerSettings::fromJson(R"({"viewDistance": 80, "maxRewind": 0.2})");
	EXPECT_EQ(settings.viewDistance, 80.0f);
	EXPECT_EQ(settings.maxRewind, 0.2f);
	EXPECT_EQ(ServerSettings::fromJson(settings.toJson()).viewDistance, 80.0f);
	for (const char* text : {R"({"viewDistance": -1})", R"({"maxRewind": 1.5})",
				 R"({"maxRewind": -0.1})", R"({"maxRewind": "long"})"}) {
		EXPECT_THROW(ServerSettings::fromJson(text), std::invalid_argument) << text;
	}
}
