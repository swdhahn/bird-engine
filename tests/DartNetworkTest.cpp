#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>

#include "dart/DartNetBridge.h"
#include "dart/DartRuntime.h"
#include "events/EventBus.h"
#include "network/NetworkSystem.h"
#include "network/replication/NetworkIdentityComponent.h"
#include "network/socket/MemoryHub.h"
#include "scene/Scene.h"

using namespace bird;
namespace fs = std::filesystem;

namespace {

struct Machine {
	explicit Machine(MemoryHub& hub) : socket(hub.open()), system(events, *socket) {
		scene.init(nullptr);
		system.setScene(&scene);
		for (const char* name : {"net.disconnected", "net.failed"}) {
			events.subscribe(name,
					[this](const EventPayload& payload) { ending = payload.getString("reason"); });
		}
	}
	EventBus events;
	std::unique_ptr<NetSocket> socket;
	Scene scene;
	NetworkSystem system;
	std::string ending;
};

/** A host and a client whose scripts share one Dart isolate. */
class DartNetwork : public ::testing::Test {
   protected:
	void SetUp() override {
		const fs::path source(BIRD_SOURCE_DIR);
		ASSERT_TRUE(dart.init(false)) << dart.lastError();
		ASSERT_TRUE(dart.loadScript((source / "tests/dart_network_script.dart").string(),
				(source / "dart/bird_engine/.dart_tool/package_config.json").string()))
				<< dart.lastError();
		host = std::make_unique<Machine>(hub);
		client = std::make_unique<Machine>(hub);
	}
	void TearDown() override {
		for (auto* machine : {&client, &host}) {
			_setDartNetwork(&(*machine)->system);
			(*machine)->scene.deinit();
			machine->reset();
		}
		_setDartNetwork(nullptr);
		dart.shutdown();
	}

	void on(Machine& machine, const char* function) {
		_setDartNetwork(&machine.system);
		ASSERT_TRUE(dart.invokeTopLevelVoid(function)) << function << ": " << dart.lastError();
	}
	void join(const std::string& provider = "device") {
		const std::string text = host->socket->localEndpoint().toString();
		JoinSettings settings;
		settings.host = text.substr(1, text.find(']') - 1);
		settings.port = host->socket->localEndpoint().port;
		settings.playerName = "Ada";
		settings.identityProvider = provider;
		client->system.session().join(settings);
		run(1.0);
		ASSERT_TRUE(client->system.session().active());
	}
	void run(double seconds) {
		constexpr float kStep = 1.0f / 60.0f;
		for (const double end = now + seconds; now < end; now += kStep) {
			for (Machine* machine : {host.get(), client.get()}) {
				_setDartNetwork(&machine->system);
				machine->system.receive(now);
				machine->system.replication().beforeStep(kStep);
				machine->system.replication().afterStep();
				machine->events.dispatchQueued();
				machine->system.transmit(now, now);
			}
			dart.pumpMessages();
			if (pause.count() > 0) std::this_thread::sleep_for(pause);
		}
	}

	DartRuntime dart;
	MemoryHub hub;
	std::unique_ptr<Machine> host;
	std::unique_ptr<Machine> client;
	double now = 1000.0;
	/** Real time for each frame, when a script waits for the clock. */
	std::chrono::milliseconds pause{0};
};

}  // namespace

TEST_F(DartNetwork, ScriptsShareAWorld) {
	on(*host, "defineWorld");
	on(*host, "declareCalls");
	on(*host, "checkOffline");
	host->system.session().host(ServerSettings());
	on(*client, "declareCalls");
	join();
	on(*host, "hostSpawns");
	run(1.0);
	on(*client, "clientSeesSpawn");
	run(1.0);
	on(*client, "callsArrived");
	on(*host, "hostChecksChanges");
	run(0.5);
	on(*client, "clientSeesChanges");

	on(*host, "declareLevels");
	on(*client, "declareLevels");
	on(*host, "changeLevel");
	run(2.0);
	on(*host, "levelChanged");
	on(*client, "levelChanged");

	// A handler that throws costs the caller its place, never the host.
	on(*host, "breakHandler");
	on(*client, "strike");
	run(0.5);
	EXPECT_EQ(client->ending, "failed remote call");
	on(*host, "hostIsAlone");

	// So does input that makes simulate() throw.
	join();
	on(*host, "breakSimulation");
	host->system.replication().spawn("player", WorldVector3(0.0), Quaternion(1, 0, 0, 0), 2);
	run(1.0);
	EXPECT_EQ(client->ending, "invalid input");

	on(*host, "hostOwnsBrokenPlayer");
	EXPECT_NO_THROW(run(0.5));
	EXPECT_EQ(host->system.session().role(), NetRole::Host);
}

TEST_F(DartNetwork, ScriptsEstablishIdentities) {
	pause = std::chrono::milliseconds(2);
	on(*host, "provideIdentity");
	on(*client, "provideIdentity");
	ServerSettings settings;
	settings.identityProviders = {"accounts"};
	host->system.session().host(settings);
	join("accounts");
	on(*host, "banAda");
	run(0.5);
	EXPECT_EQ(client->ending, "banned: rude");
	on(*host, "unbanAda");
	client->ending.clear();
	on(*client, "returnToHost");
	run(1.0);
	EXPECT_TRUE(client->system.session().active());

	client->system.session().close();
	on(*host, "breakIdentity");
	on(*client, "returnToHost");
	run(1.0);
	EXPECT_EQ(client->ending, "identity not verified");
}

TEST_F(DartNetwork, ScriptsFindServers) {
	ServerSettings settings;
	settings.name = "Arena";
	settings.scene = "desert";
	settings.gameId = "dart-search";
	settings.bindAddress = "127.0.0.1";
	settings.port = 0;
	settings.publicListing = true;
	settings.setPassword("secret");
	NetSession server;	// a real socket, since the search opens one as well
	server.host(settings);
	_setDartNetwork(&client->system);
	const auto port = static_cast<uintptr_t>(server.localEndpoint().port);
	ASSERT_TRUE(dart.invokeTopLevelPtr("findServers", reinterpret_cast<void*>(port)));
	for (int frame = 0; frame < 400 && client->ending.empty(); frame++) {
		_setDartNetwork(&client->system);
		client->system.receive(now);
		client->events.dispatchQueued();
		server.poll(now);
		server.flush(now);
		dart.pumpMessages();
		now += 0.005;
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
		if (client->system.browser()->finished()) client->ending = "finished";
	}
	EXPECT_EQ(client->ending, "finished");
	std::this_thread::sleep_for(std::chrono::milliseconds(80));
	dart.pumpMessages();
	EXPECT_TRUE(dart.invokeTopLevelVoid("checkServers")) << dart.lastError();
}
