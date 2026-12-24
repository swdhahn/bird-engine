#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "events/EventBus.h"
#include "network/NetworkSystem.h"
#include "network/replication/NetworkIdentityComponent.h"
#include "network/socket/MemoryHub.h"
#include "network/socket/NetSimulator.h"
#include "physics/PhysicsServer.h"
#include "scene/Scene.h"
#include "serialization/BuiltinComponents.h"
#include "serialization/PrefabManager.h"
#include "serialization/SceneSerializer.h"
#include "world/StreamedWorld.h"
#include "world/StreamingSource.h"
#include "world/WorldManifest.h"

using namespace bird;
namespace fs = std::filesystem;

namespace {

using Log = std::vector<std::string>;

struct Machine {
	Machine(MemoryHub& hub, const NetConditions& conditions, uint32_t seed)
		: plug(hub.open()), socket(*plug, conditions, seed), system(events, socket) {
		scene.init(nullptr);
		system.setScene(&scene);
		for (const char* name : {"net.level_loading", "net.level_ready"}) {
			events.subscribe(name, [this, name](const EventPayload& payload) {
				log.push_back(std::string(name).substr(4) + " " + payload.getString("level"));
			});
		}
		events.subscribe("net.player_ready", [this](const EventPayload& payload) {
			ready.push_back(static_cast<uint32_t>(payload.getInt("peerId")));
			if (onReady) onReady(ready.back());
		});
		for (const char* name : {"net.failed", "net.disconnected"}) {
			events.subscribe(name,
					[this](const EventPayload& payload) { ending = payload.getString("reason"); });
		}
		for (const std::string name : {"forest", "cave"}) {
			system.levels().registerLevel(name, [this, name](Scene& level) {
				auto marker = _own_mk<WorldObject>();
				marker->setName(name);
				level.addChild(std::move(marker));
				if (stall) stall();
			});
		}
	}

	/** Names of the level markers and the number of spawned objects. */
	std::string world() {
		std::string text;
		for (Scene* level : scene.getChildrenScenes()) {
			for (const auto& child : level->getChildren()) text += child->getName() + " ";
		}
		return text + std::to_string(system.replication().count());
	}

	EventBus events;
	std::unique_ptr<NetSocket> plug;
	NetSimulator socket;
	Scene scene;
	NetworkSystem system;
	Log log;
	std::vector<uint32_t> ready;
	std::function<void(uint32_t)> onReady;
	/** Runs while a level loads. */
	std::function<void()> stall;
	/** This machine computes no frames before this time. */
	double busyUntil = 0.0;
	std::string ending;
};

class NetLevels : public ::testing::Test {
   protected:
	void SetUp() override {
		registerBuiltinComponents();
		PrefabManager::get()->clear();
		WorldObject actor;
		ASSERT_TRUE(PrefabManager::get()->registerPrefabFromEntity("actor", &actor));
	}
	void TearDown() override {
		machines.clear();
		PrefabManager::get()->clear();
	}

	Machine& add(const NetConditions& conditions = {}) {
		machines.push_back(std::make_unique<Machine>(
				hub, conditions, static_cast<uint32_t>(machines.size() + 1)));
		return *machines.back();
	}
	void join(Machine& client) {
		const NetEndpoint address = machines.front()->socket.localEndpoint();
		const std::string text = address.toString();
		JoinSettings request;
		request.host = text.substr(1, text.find(']') - 1);
		request.port = address.port;
		client.system.session().join(request);
	}
	/** Loading takes this machine as long as the network waits in vain for its frames. */
	void slow(Machine& machine, double seconds) {
		machine.stall = [this, &machine, seconds] { machine.busyUntil = now + seconds; };
	}
	void run(double seconds) {
		for (const double end = now + seconds; now < end; now += 1.0 / 60.0) {
			for (auto& machine : machines) {
				if (now < machine->busyUntil) continue;
				machine->socket.update(now);
				machine->system.receive(now);
				machine->events.dispatchQueued();
				if (now >= machine->busyUntil) machine->system.transmit(now, now);
			}
		}
	}

	PhysicsServer physics{PhysicsServerSettings{8 * 1024 * 1024, 2}};
	MemoryHub hub;
	std::vector<std::unique_ptr<Machine>> machines;
	ServerSettings settings;
	double now = 1000.0;
};

constexpr NetConditions kBadLink{0.1, 0.02, 0.1, 0.02};

}  // namespace

TEST_F(NetLevels, EveryoneFollowsTheHost) {
	Machine& host = add(kBadLink);
	Machine& near = add(kBadLink);
	Machine& distant = add(kBadLink);
	host.onReady = [&](uint32_t peerId) {
		host.system.replication().spawn(
				"actor", WorldVector3(peerId, 0.0, 0.0), {1, 0, 0, 0}, peerId);
	};
	settings.scene = "forest";
	host.system.session().host(settings);
	join(near);
	run(5.0);
	EXPECT_EQ(host.world(), "forest 2");
	EXPECT_EQ(near.world(), "forest 2");
	EXPECT_EQ(near.log, (Log{"level_loading forest", "level_ready forest"}));

	// A player who arrives during a change, and one who loads slowly.
	slow(distant, 20.0);
	host.system.levels().change("cave");
	EXPECT_THROW(near.system.levels().change("cave"), std::logic_error);
	join(distant);
	run(10.0);
	EXPECT_EQ(near.world(), "cave 2");
	EXPECT_TRUE(distant.system.levels().current().empty() || distant.busyUntil > now);
	EXPECT_EQ(host.ready.size(), 4u) << "the slow player is not ready yet";
	run(20.0);
	EXPECT_EQ(host.ready.size(), 5u);
	for (Machine* machine : {&host, &near, &distant}) EXPECT_EQ(machine->world(), "cave 3");

	host.system.levels().change("forest");
	distant.stall = nullptr;
	run(5.0);
	for (Machine* machine : {&host, &near, &distant}) {
		EXPECT_EQ(machine->world(), "forest 3");
		EXPECT_EQ(machine->ending, "");
	}
	EXPECT_EQ(host.system.session().settings().scene, "forest");
}

TEST_F(NetLevels, PersistentObjectsRemain) {
	Machine& host = add();
	Machine& client = add();
	host.system.session().host(settings);
	join(client);
	run(1.0);
	auto& objects = host.system.replication();
	WorldObject* kept = objects.spawn("actor", WorldVector3(1.0, 0.0, 0.0));
	objects.spawn("actor", WorldVector3(2.0, 0.0, 0.0));
	objects.setPersistent(kept, true);
	run(0.5);
	const uint32_t netId = NetworkIdentityComponent::find(*kept)->getNetId();
	WorldObject* copy = client.system.replication().find(netId);
	ASSERT_NE(copy, nullptr);

	host.system.levels().change("cave");
	run(2.0);
	EXPECT_EQ(host.world(), "cave 1");
	EXPECT_EQ(client.world(), "cave 1");
	EXPECT_EQ(client.system.replication().find(netId), copy) << "recreated instead of kept";
	kept->setWorldPosition(WorldVector3(9.0, 0.0, 0.0));
	run(1.0);
	EXPECT_NEAR(copy->getWorldPosition().x, 9.0, 0.01) << "updates did not resume";
}

TEST_F(NetLevels, AHostMayLoadLongerThanTheTimeout) {
	Machine& host = add();
	Machine& client = add();
	settings.timeoutSeconds = 3.0f;
	host.system.session().host(settings);
	join(client);
	run(1.0);
	slow(host, 25.0);  // the client gives up after 10 s of silence at other times
	host.system.levels().change("cave");
	run(30.0);
	EXPECT_EQ(client.ending, "");
	EXPECT_EQ(client.world(), "cave 0");
	EXPECT_EQ(host.ready, (std::vector<uint32_t>{0, 1}));
	EXPECT_NEAR(client.system.session().serverSeconds(), now, 0.1);

	host.busyUntil = 1.0e9;
	run(12.0);
	EXPECT_EQ(client.ending, "timeout") << "patience must end with the loading";
}

TEST_F(NetLevels, AMissingOrBrokenLevelEndsOnlyThatClient) {
	Machine& host = add();
	Machine& broken = add();
	Machine& sound = add();
	host.system.levels().registerLevel("extra", [](Scene&) {});
	sound.system.levels().registerLevel("extra", [](Scene&) {});
	broken.stall = [] { throw std::runtime_error("no space"); };
	host.system.session().host(settings);
	join(broken);
	join(sound);
	run(1.0);
	host.system.levels().change("cave");
	run(2.0);
	EXPECT_EQ(broken.ending, "level 'cave' failed to load");
	EXPECT_EQ(broken.world(), "0") << "half a level remained";
	EXPECT_EQ(sound.world(), "cave 0");

	broken.stall = nullptr;
	join(broken);
	run(2.0);
	EXPECT_EQ(broken.world(), "cave 0");
	host.system.levels().change("extra");
	run(2.0);
	EXPECT_EQ(broken.ending, "unknown level 'extra'");
	EXPECT_EQ(sound.ending, "");
	EXPECT_EQ(sound.system.levels().current(), "extra");
}

TEST_F(NetLevels, APlayerWhoNeverLoadsIsRemoved) {
	Machine& host = add();
	Machine& client = add();
	settings.loadSeconds = 4.0f;
	host.system.session().host(settings);
	join(client);
	run(1.0);
	// Answers everything except that the level is loaded.
	client.system.replication()._setLevelPort(
			[](uint32_t, const uint8_t*, size_t) { return std::string(); },
			[](uint32_t) { return true; });
	host.system.levels().change("cave");
	run(6.0);
	EXPECT_EQ(client.ending, "loading took too long");

	join(client);
	run(1.0);
	const uint8_t forged[] = {2, 99, 0, 0, 0, 0, 0};  // ready, for a change that never was
	client.system.replication()._sendLevel(kHostPeerId, forged, sizeof(forged));
	run(1.0);
	EXPECT_EQ(client.ending, "invalid level message");
}

TEST_F(NetLevels, ReplaysChangeLevelsToo) {
	for (const bool recordHost : {false, true}) {
		const std::string path =
				(fs::temp_directory_path() /
						("bird-level-rec" + std::to_string(std::chrono::steady_clock::now()
															.time_since_epoch()
															.count())))
						.string();
		machines.clear();
		Machine& host = add(kBadLink);
		Machine& client = add(kBadLink);
		settings.scene = "forest";
		host.system.session().host(settings);
		if (recordHost) host.system.session().record(path);
		join(client);
		if (!recordHost) client.system.session().record(path);
		run(3.0);
		host.system.levels().change("cave");
		run(3.0);
		Machine& recorded = recordHost ? host : client;
		const Log log = recorded.log;
		const std::vector<uint32_t> ready = recorded.ready;
		EXPECT_EQ(recorded.world(), "cave 0");
		machines.clear();

		Machine& repeated = add();
		NetSession& session = repeated.system.session();
		session.replay(std::make_unique<SessionReplay>(path));
		for (int frame = 0; session.replaying()->nextFrame(); frame++) {
			// The test, not a script, changed the level of the host.
			if (recordHost && frame == 180) repeated.system.levels().change("cave");
			const double seconds = session.replaying()->seconds();
			repeated.system.receive(seconds);
			repeated.events.dispatchQueued();
			repeated.system.transmit(seconds, seconds);
		}
		EXPECT_EQ(repeated.log, log);
		EXPECT_EQ(repeated.ready, ready);
		EXPECT_EQ(repeated.world(), "cave 0");
		machines.clear();  // closes the file
		fs::remove(path);
		fs::remove(path + ".key");
	}
}

TEST_F(NetLevels, WorkOfflineAndFromFiles) {
	Machine& machine = add();
	const std::string path =
			(fs::temp_directory_path() /
					("bird-level" +
							std::to_string(
									std::chrono::steady_clock::now().time_since_epoch().count())))
					.string();
	{
		Scene saved;
		auto marker = _own_mk<WorldObject>();
		marker->setName("saved");
		saved.addChild(std::move(marker));
		ASSERT_TRUE(SceneSerializer::saveSceneToFile(&saved, path));
	}
	LevelSystem& levels = machine.system.levels();
	levels.registerLevelFile("file", path);
	levels.registerLevelFile("absent", path + ".missing");
	EXPECT_THROW(levels.registerLevelFile("file", path), std::invalid_argument);
	EXPECT_THROW(levels.registerLevel("", [](Scene&) {}), std::invalid_argument);
	EXPECT_THROW(levels.registerLevel("empty", {}), std::invalid_argument);
	EXPECT_THROW(levels.change("unknown"), std::invalid_argument);

	machine.system.replication().spawn("actor", WorldVector3(0.0));
	levels.change("file");
	EXPECT_TRUE(levels.loading());
	run(0.2);
	EXPECT_FALSE(levels.loading());
	EXPECT_EQ(machine.world(), "saved 0");
	levels.change("cave");
	run(0.2);
	EXPECT_EQ(machine.world(), "cave 0");
	levels.change("absent");
	EXPECT_THROW(run(0.2), std::runtime_error);
	fs::remove(path);
}

TEST_F(NetLevels, AStreamedWorldCanBeALevel) {
	const std::string directory =
			(fs::temp_directory_path() / "bird_world_as_level").generic_string();
	fs::remove_all(directory);
	fs::create_directories(directory);
	WorldManifest manifest;
	manifest.grid.cellSize = 100.0;
	manifest.objects.loadRadius = 120.0f;
	std::ofstream(directory + "/" + WorldManifest::kFileName) << manifest.toJson();
	{
		Scene editor;
		editor.init(nullptr);
		auto component = _own_mk<StreamedWorld>(directory, 0u);
		StreamedWorld* world = component.get();
		editor.addComponent(std::move(component));
		std::vector<WorldObject*> lamps;
		for (const double x : {50.0, 40050.0}) {
			auto lamp = _own_mk<WorldObject>();
			lamp->setName("lamp");
			lamp->setWorldPosition(WorldVector3(x, 0.0, 50.0));
			lamps.push_back(lamp.get());
			editor.addChild(std::move(lamp));
		}
		world->streamObjects(lamps);
	}

	Machine& host = add();
	Machine& west = add();
	Machine& east = add();
	std::map<Machine*, StreamedWorld*> worlds;
	for (Machine* machine : {&host, &west, &east}) {
		machine->system.levels().registerLevel("open", [&, machine](Scene& level) {
			auto component = _own_mk<StreamedWorld>(directory, 0u);
			worlds[machine] = component.get();
			level.addComponent(std::move(component));
		});
	}
	settings.scene = "open";
	settings.viewDistance = 200.0f;
	host.onReady = [&](uint32_t peerId) {
		if (peerId == kHostPeerId) return;
		host.system.replication().spawn("actor",
				WorldVector3(peerId == 1 ? 60.0 : 40060.0, 0.0, 50.0), {1, 0, 0, 0}, peerId);
	};
	host.system.session().host(settings);
	join(west);
	run(1.0);
	join(east);
	run(2.0);
	ASSERT_EQ(worlds.size(), 3u);
	const auto lampsNear = [&](Machine& machine, const std::vector<WorldVector3>& viewpoints) {
		worlds.at(&machine)->finishLoading(viewpoints);
		std::vector<double> places;
		const std::function<void(Scene&)> search = [&](Scene& scene) {
			for (const auto& child : scene.getChildren()) {
				if (child->getName() == "lamp") places.push_back(child->getWorldPosition().x);
				if (auto* inner = dynamic_cast<Scene*>(child.get())) search(*inner);
			}
		};
		search(machine.scene);
		std::sort(places.begin(), places.end());
		return places;
	};
	const WorldVector3 here(60.0, 0.0, 50.0);
	const WorldVector3 there(40060.0, 0.0, 50.0);
	EXPECT_EQ(lampsNear(west, {here}), std::vector<double>{50.0});
	EXPECT_EQ(lampsNear(east, {there}), std::vector<double>{40050.0});
	EXPECT_EQ(lampsNear(host, {here, there}), (std::vector<double>{50.0, 40050.0}));
	EXPECT_EQ(host.system.replication().count(), 2u);
	EXPECT_EQ(west.system.replication().count(), 1u) << "sees a player 40 km away";
	WorldObject* own = east.system.replication().find(2);
	ASSERT_NE(own, nullptr);
	EXPECT_NEAR(own->getWorldPosition().x, 40060.0, 0.01);

	host.system.levels().change("cave");
	run(2.0);
	EXPECT_EQ(west.world(), "cave 1");
	EXPECT_EQ(east.world(), "cave 1");
	fs::remove_all(directory);
}
