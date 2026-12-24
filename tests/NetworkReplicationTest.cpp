#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "events/EventBus.h"
#include "network/NetworkSystem.h"
#include "network/replication/InterestGrid.h"
#include "network/replication/NetworkIdentityComponent.h"
#include "network/socket/MemoryHub.h"
#include "network/socket/NetSimulator.h"
#include "network/wire/NetBuffer.h"
#include "physics/CharacterControllerComponent.h"
#include "physics/PhysicsServer.h"
#include "physics/RigidBodyComponent.h"
#include "scene/Scene.h"
#include "serialization/BuiltinComponents.h"
#include "serialization/ComponentRegistry.h"
#include "serialization/PrefabManager.h"

using namespace bird;

namespace {

enum class Mood : int32_t { Calm = 0, Angry = -7 };

/** Hears of every arriving mood, as the script of a game does. */
std::function<void(WorldObject*)> onMood;

class NetProbeComponent : public Component {
   public:
	void init() override {}
	void deinit() override {}

	int32_t health = 100;
	bool armed = false;
	float heat = 0.0f;
	Vector3 aim{0.0f};
	uint64_t score = 0;
	double distance = 0.0;
	Quaternion lean{1.0f, 0.0f, 0.0f, 0.0f};
	Mood mood = Mood::Calm;
	/** Not replicated. */
	int32_t secret = 1;
};

void registerProbe() {
	registerBuiltinComponents();
	auto& registry = ComponentRegistry::instance();
	if (registry.isRegistered("NetProbeComponent")) return;
	registry.registerComponent<NetProbeComponent>(
			"NetProbeComponent", [](ComponentMetaBuilder<NetProbeComponent>& b) {
				using P = NetProbeComponent;
				b.field("health", &P::health).replicated();
				b.field("armed", &P::armed).replicated();
				b.field("heat", &P::heat).replicated(NetQuant{0.0f, 100.0f, 0.1f});
				b.field("aim", &P::aim).replicated();
				b.field("score", &P::score).replicated();
				b.field("distance", &P::distance).replicated();
				b.field("lean", &P::lean).replicated();
				b.enumField<Mood>(
						 "mood", [](const P& c) { return c.mood; },
						 [](P& c, Mood mood) {
							 c.mood = mood;
							 if (onMood) onMood(c.world_object());
						 })
						.replicated();
				b.field("secret", &P::secret);
			});
}

template <typename T>
T* component(WorldObject* object) {
	for (const auto& candidate : object->getComponents()) {
		if (auto* found = dynamic_cast<T*>(candidate.get())) return found;
	}
	return nullptr;
}

void registerActor(const std::string& name) {
	WorldObject actor;
	actor.addComponent(_own_mk<NetProbeComponent>());
	ASSERT_TRUE(PrefabManager::get()->registerPrefabFromEntity(name, &actor));
}

struct Machine {
	Machine(MemoryHub& hub, const NetConditions& conditions, uint32_t seed)
		: plug(hub.open()), socket(*plug, conditions, seed), system(events, socket) {
		scene.init(nullptr);
		system.replication().setScene(&scene);
		for (const char* name : {"net.failed", "net.disconnected"}) {
			events.subscribe(name,
					[this](const EventPayload& payload) { ending = payload.getString("reason"); });
		}
	}

	ReplicationSystem& replication() {
		return system.replication();
	}

	EventBus events;
	std::unique_ptr<NetSocket> plug;
	NetSimulator socket;
	Scene scene;
	NetworkSystem system;
	std::string ending;
};

class NetReplication : public ::testing::Test {
   protected:
	void SetUp() override {
		registerProbe();
		PrefabManager::get()->clear();
		registerActor("actor");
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

	/** The first machine added must be the host. */
	void host() {
		machines.front()->system.session().host(settings);
	}

	void join(Machine& client) {
		const NetEndpoint address = machines.front()->socket.localEndpoint();
		const std::string text = address.toString();
		JoinSettings request;
		request.host = text.substr(1, text.find(']') - 1);
		request.port = address.port;
		request.playerName = "Ada";
		client.ending.clear();
		client.system.session().join(request);
	}

	template <typename EachFrame>
	void run(double seconds, EachFrame eachFrame) {
		for (const double end = now + seconds; now < end; now += 1.0 / 120.0) {
			for (auto& machine : machines) {
				machine->socket.update(now);  // a closed session no longer does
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

	MemoryHub hub;
	std::vector<std::unique_ptr<Machine>> machines;
	ServerSettings settings;
	double now = 1000.0;
};

constexpr NetConditions kBadLink{0.15, 0.02, 0.05, 0.01};

uint32_t idOf(WorldObject* object) {
	return component<NetworkIdentityComponent>(object)->getNetId();
}

}  // namespace

TEST_F(NetReplication, SpawnsWithItsStateForPresentAndLatePlayers) {
	Machine& server = add();
	Machine& early = add();
	Machine& late = add();
	host();
	join(early);
	run(0.5);

	const WorldVector3 place(-120000.25, 3.5, 8.0e6);
	const Quaternion turned = glm::angleAxis(1.0f, glm::normalize(Vector3(1.0f, 2.0f, 3.0f)));
	WorldObject* actor = server.replication().spawn("actor", place, turned, 1);
	actor->setScale(Vector3(2.0f, 3.0f, 4.0f));
	auto* probe = component<NetProbeComponent>(actor);
	probe->health = -5;
	probe->armed = true;
	probe->heat = 42.5f;
	probe->aim = Vector3(0.1f, -0.2f, 1.0e9f);
	probe->score = 0xfedcba9876543210ull;
	probe->distance = -1.0e-300;
	probe->lean = turned;
	probe->mood = Mood::Angry;
	probe->secret = 99;
	run(0.5);
	join(late);
	run(0.5);

	for (Machine* client : {&early, &late}) {
		WorldObject* copy = client->replication().find(idOf(actor));
		ASSERT_NE(copy, nullptr);
		EXPECT_LT(glm::length(copy->getWorldPosition() - place), 0.002);
		EXPECT_GT(std::fabs(glm::dot(copy->getWorldRotation(), turned)), 0.9999f);
		EXPECT_EQ(copy->getScale(), Vector3(2.0f, 3.0f, 4.0f));
		const auto* mirrored = component<NetProbeComponent>(copy);
		EXPECT_EQ(mirrored->health, -5);
		EXPECT_TRUE(mirrored->armed);
		EXPECT_NEAR(mirrored->heat, 42.5f, 0.1f);
		EXPECT_EQ(mirrored->aim, probe->aim);
		EXPECT_EQ(mirrored->score, probe->score);
		EXPECT_EQ(mirrored->distance, probe->distance);
		EXPECT_GT(std::fabs(glm::dot(mirrored->lean, turned)), 0.9999f);
		EXPECT_EQ(mirrored->mood, Mood::Angry);
		EXPECT_EQ(mirrored->secret, 1);
		const auto* identity = component<NetworkIdentityComponent>(copy);
		EXPECT_FALSE(identity->hasAuthority());
		EXPECT_EQ(identity->getOwnerPeerId(), 1u);
	}
	EXPECT_TRUE(component<NetworkIdentityComponent>(actor)->hasAuthority());
}

TEST_F(NetReplication, TwoPlayersSeeEachOtherMoveSmoothlyOnABadLink) {
	Machine& server = add(kBadLink);
	Machine& ada = add(kBadLink);
	Machine& bob = add(kBadLink);
	host();
	join(ada);
	join(bob);
	run(3.0);
	ASSERT_EQ(server.system.session().roster().size(), 3u);

	WorldObject* actors[2] = {
			server.replication().spawn("actor", WorldVector3(10.0, 0.0, 0.0), {1, 0, 0, 0}, 1),
			server.replication().spawn("actor", WorldVector3(-10.0, 0.0, 0.0), {1, 0, 0, 0}, 2)};
	const uint32_t ids[2] = {idOf(actors[0]), idOf(actors[1])};
	const double start = now;
	const double speed = 5.0;
	const auto pathAt = [&](int actor, double seconds) {
		const double angle =
				(seconds - start) * speed / 10.0 + (actor == 0 ? 0.0 : glm::pi<double>());
		return WorldVector3(std::cos(angle), 0.0, std::sin(angle)) * 10.0;
	};
	const auto drive = [&] {
		for (int actor = 0; actor < 2; actor++) actors[actor]->setWorldPosition(pathAt(actor, now));
	};
	run(2.0, drive);

	Machine* viewers[2] = {&bob, &ada};	 // each watches the other's actor
	WorldVector3 previous[2];
	for (int actor = 0; actor < 2; actor++) {
		WorldObject* copy = viewers[actor]->replication().find(ids[actor]);
		ASSERT_NE(copy, nullptr);
		previous[actor] = copy->getWorldPosition();
	}
	double longestStep = 0.0;
	double worstOffset = 0.0;
	double worstLag = 0.0;
	run(10.0, [&] {
		drive();
		for (int actor = 0; actor < 2; actor++) {
			const WorldVector3 shown =
					viewers[actor]->replication().find(ids[actor])->getWorldPosition();
			longestStep = std::max(longestStep, glm::length(shown - previous[actor]));
			worstOffset = std::max(worstOffset, std::fabs(glm::length(shown) - 10.0));
			worstLag = std::max(worstLag, glm::length(shown - pathAt(actor, now)) / speed);
			previous[actor] = shown;
		}
	});
	// A frame covers 0.042 m at this speed.
	EXPECT_LT(longestStep, 0.05);
	EXPECT_LT(worstOffset, 0.02);
	EXPECT_LT(worstLag, 0.32);	// latency, jitter, and the interpolation delay
}

TEST_F(NetReplication, ChangesConvergeDespiteLoss) {
	Machine& server = add({0.05, 0.05, 0.3, 0.1});
	Machine& client = add({0.05, 0.05, 0.3, 0.1});
	host();
	join(client);
	run(5.0);
	std::vector<WorldObject*> actors;
	for (int index = 0; index < 40; index++) {
		actors.push_back(server.replication().spawn("actor", WorldVector3(index, 0.0, 0.0)));
	}
	std::mt19937 random(7);
	run(3.0, [&] {
		auto* probe = component<NetProbeComponent>(actors[random() % actors.size()]);
		probe->health = static_cast<int32_t>(random());
		probe->score = random();
		probe->world_object()->setWorldPosition(WorldVector3(random() % 100, 1.0, 2.0));
	});
	run(3.0);
	for (WorldObject* actor : actors) {
		WorldObject* copy = client.replication().find(idOf(actor));
		ASSERT_NE(copy, nullptr);
		EXPECT_EQ(component<NetProbeComponent>(copy)->health,
				component<NetProbeComponent>(actor)->health);
		EXPECT_EQ(component<NetProbeComponent>(copy)->score,
				component<NetProbeComponent>(actor)->score);
		EXPECT_LT(glm::length(copy->getWorldPosition() - actor->getWorldPosition()), 0.002);
	}
}

TEST_F(NetReplication, AFullLinkUpdatesEveryObjectInTurn) {
	Machine& server = add({0.05, 0.0, 0.0, 0.0});
	Machine& client = add({0.05, 0.0, 0.0, 0.0});
	host();
	join(client);
	std::vector<WorldObject*> actors;
	for (int index = 0; index < 1500; index++) {
		actors.push_back(server.replication().spawn("actor", WorldVector3(index, 0.0, 0.0)));
	}
	run(4.0);
	ASSERT_EQ(client.replication().count(), actors.size());
	int32_t round = 1000;
	run(4.0, [&] {
		round++;
		for (WorldObject* actor : actors) {
			component<NetProbeComponent>(actor)->health = round;
			component<NetProbeComponent>(actor)->score = static_cast<uint64_t>(round) << 32;
		}
	});
	int32_t oldest = round;
	for (WorldObject* actor : actors) {
		WorldObject* copy = client.replication().find(idOf(actor));
		oldest = std::min(oldest, component<NetProbeComponent>(copy)->health);
	}
	EXPECT_GT(oldest, round - 120) << "an object waited longer than a second";
}

TEST_F(NetReplication, RestingObjectsCostNothing) {
	Machine& server = add();
	Machine& client = add();
	host();
	join(client);
	for (int index = 0; index < 200; index++) {
		server.replication().spawn("actor", WorldVector3(index, 0.0, 0.0));
	}
	run(2.0);
	const uint64_t before = server.system.session().stats(1)->bytesSent;
	run(1.0);
	EXPECT_LT(server.system.session().stats(1)->bytesSent - before, 3000u);
}

TEST_F(NetReplication, RemovalReachesEveryMachine) {
	Machine& server = add();
	Machine& ada = add();
	Machine& bob = add();
	host();
	join(ada);
	run(0.5);
	join(bob);
	run(0.5);
	WorldObject* removed = server.replication().spawn("actor", WorldVector3(0.0));
	WorldObject* despawned = server.replication().spawn("actor", WorldVector3(1.0));
	server.replication().spawn("actor", WorldVector3(2.0), {1, 0, 0, 0}, 1);
	WorldObject* kept = server.replication().spawn("actor", WorldVector3(3.0));
	const uint32_t keptId = idOf(kept);
	run(0.5);
	ASSERT_EQ(bob.replication().count(), 4u);
	EXPECT_THROW(ada.replication().despawn(removed), std::logic_error);
	EXPECT_THROW(ada.replication().spawn("actor", WorldVector3(0.0)), std::logic_error);

	server.scene.removeChild(removed);
	server.replication().despawn(despawned);
	run(0.5);
	EXPECT_EQ(bob.replication().count(), 2u);
	EXPECT_EQ(bob.scene.getChildren().size(), 2u);

	ada.system.session().close();  // takes its own object along
	run(0.5);
	EXPECT_EQ(ada.replication().count(), 0u);
	EXPECT_TRUE(ada.scene.getChildren().empty());
	EXPECT_EQ(server.replication().count(), 1u);
	EXPECT_EQ(bob.replication().count(), 1u);
	EXPECT_NE(bob.replication().find(keptId), nullptr);

	server.system.session().close();
	run(0.5);
	EXPECT_TRUE(bob.scene.getChildren().empty());
	EXPECT_EQ(server.replication().find(keptId), kept);
}

TEST_F(NetReplication, OfflineObjectsAreSharedByTheHostAndReplacedOnAClient) {
	Machine& server = add();
	Machine& client = add();
	WorldObject* world = server.replication().spawn("actor", WorldVector3(5.0));
	client.replication().spawn("actor", WorldVector3(6.0));
	host();
	join(client);
	run(0.5);
	ASSERT_EQ(client.scene.getChildren().size(), 1u);
	EXPECT_NE(client.replication().find(idOf(world)), nullptr);

	// Rejoining must not duplicate anything.
	client.system.session().close();
	join(client);
	run(0.5);
	EXPECT_EQ(client.scene.getChildren().size(), 1u);
}

TEST_F(NetReplication, RejectsUnusableSpawns) {
	Machine& server = add();
	EXPECT_THROW(server.replication().spawn("nothing", WorldVector3(0.0)), std::invalid_argument);
	EXPECT_THROW(server.replication().spawn(
						 "actor", WorldVector3(std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0)),
			std::invalid_argument);
	server.replication().setScene(nullptr);
	EXPECT_THROW(server.replication().spawn("actor", WorldVector3(0.0)), std::logic_error);
	EXPECT_EQ(server.replication().count(), 0u);
}

TEST_F(NetReplication, DifferentPrefabsEndTheSessionWithAReason) {
	Machine& server = add();
	Machine& client = add();
	server.replication().spawn("actor", WorldVector3(0.0));
	host();
	PrefabManager::get()->clear();
	join(client);
	run(0.5);
	EXPECT_EQ(client.ending, "unknown prefab 'actor'");

	WorldObject bare;
	PrefabManager::get()->registerPrefabFromEntity("actor", &bare);
	join(client);
	run(0.5);
	EXPECT_EQ(client.ending, "prefab 'actor' differs from the host's");
	EXPECT_TRUE(client.scene.getChildren().empty());
}

TEST_F(NetReplication, PhysicsOfMirroredObjectsFollowsTheHost) {
	PhysicsServer physics{PhysicsServerSettings{8 * 1024 * 1024, 2}};
	{
		WorldObject crate;
		crate.addComponent(_own_mk<RigidBodyComponent>(CollisionShape::box(Vector3(0.5f))));
		PrefabManager::get()->registerPrefabFromEntity("crate", &crate);
		WorldObject walker;
		walker.addComponent(_own_mk<CharacterControllerComponent>());
		PrefabManager::get()->registerPrefabFromEntity("walker", &walker);
	}
	Machine& server = add();
	Machine& client = add();
	host();
	join(client);
	run(0.5);
	WorldObject* crate = server.replication().spawn("crate", WorldVector3(0.0, 100.0, 0.0));
	WorldObject* walker = server.replication().spawn("walker", WorldVector3(20.0, 100.0, 0.0));
	run(1.0, [&] { physics.step(1.0f / 120.0f); });
	ASSERT_LT(crate->getWorldPosition().y, 97.0);
	for (WorldObject* original : {crate, walker}) {
		WorldObject* copy = client.replication().find(idOf(original));
		ASSERT_NE(copy, nullptr);
		// Only the interpolation delay separates them, so gravity acts once.
		EXPECT_GE(copy->getWorldPosition().y, original->getWorldPosition().y);
		EXPECT_LT(copy->getWorldPosition().y - original->getWorldPosition().y, 2.0);
	}
	auto* body = component<RigidBodyComponent>(client.replication().find(idOf(crate)));
	EXPECT_EQ(body->getMotionType(), MotionType::Kinematic);
	EXPECT_THROW(body->setMotionType(MotionType::Dynamic), std::logic_error);
	EXPECT_EQ(component<RigidBodyComponent>(crate)->getMotionType(), MotionType::Dynamic);
	machines.clear();  // the scenes hold physics worlds of the server above
}

TEST_F(NetReplication, AChangeMayRemoveItsObject) {
	Machine& server = add();
	Machine& client = add();
	WorldObject* actor = server.replication().spawn("actor", WorldVector3(0.0));
	host();
	join(client);
	run(0.5);
	WorldObject* copy = client.replication().find(1);
	ASSERT_NE(copy, nullptr);
	onMood = [&](WorldObject* object) {
		if (object == copy) client.scene.removeChild(object);
	};
	// Fields before and after the one whose arrival removes the object.
	component<NetProbeComponent>(actor)->health = 0;
	component<NetProbeComponent>(actor)->mood = Mood::Angry;
	run(0.5);
	onMood = nullptr;
	EXPECT_EQ(client.replication().count(), 0u);
	EXPECT_TRUE(client.system.session().active()) << client.ending;
	component<NetProbeComponent>(actor)->health = 50;
	run(0.5);
	EXPECT_TRUE(client.system.session().active()) << client.ending;
}

/** A clock and moments that no session reaches, though each number is finite. */
TEST_F(NetReplication, AbsurdMomentsEndTheSession) {
	Machine& server = add();
	Machine& client = add();
	host();
	join(client);
	run(0.5);
	ByteWriter update;
	update.u8(0);
	update.u32(1);
	update.u32(0);
	uint64_t bits = 0;
	const double seconds = 1.0e300;
	std::memcpy(&bits, &seconds, sizeof(bits));
	update.u64(bits);
	server.system.session().sendReplication(client.system.session().localPeerId(),
			NetChannel::Reliable, update.data().data(), update.data().size());
	run(0.2);
	EXPECT_EQ(client.ending, "invalid replication data");
}

TEST_F(NetReplication, SurvivesDamagedData) {
	Machine& server = add();
	Machine& client = add();
	server.replication().spawn("actor", WorldVector3(1.0, 2.0, 3.0));
	host();

	// Record genuine messages with a client whose replication is replaced.
	std::vector<std::vector<uint8_t>> genuine;
	{
		Machine& spy = add();
		spy.system.session().setReplicationHandler([&](uint32_t, const uint8_t* data, size_t size) {
			genuine.emplace_back(data, data + size);
			return std::string();
		});
		join(spy);
		WorldObject* mover = server.replication().spawn("actor", WorldVector3(0.0));
		run(0.5, [&] { mover->setWorldPosition(WorldVector3(now, 0.0, 0.0)); });
		server.replication().despawn(mover);
		run(0.2);
		machines.pop_back();
	}
	ASSERT_GT(genuine.size(), 10u);

	std::mt19937 random(11);
	int endings = 0;
	for (int message = 0; message < 3000; message++) {
		if (!client.system.session().active()) {
			endings++;
			join(client);
			run(0.4);
			ASSERT_TRUE(client.system.session().active()) << client.ending;
		}
		std::vector<uint8_t> bytes = genuine[random() % genuine.size()];
		for (uint32_t flips = random() % 4; flips > 0; flips--) {
			bytes[random() % bytes.size()] ^= static_cast<uint8_t>(1u << (random() % 8));
		}
		if (random() % 4 == 0) bytes.resize(1 + random() % bytes.size());
		const uint32_t peer = client.system.session().localPeerId();
		server.system.session().sendReplication(
				peer, NetChannel::Reliable, bytes.data(), bytes.size());
		run(0.04);
	}
	EXPECT_GT(endings, 100);
}

TEST(InterestGrid, FindsEveryPointWithinReach) {
	std::mt19937 random(11);
	std::uniform_real_distribution<double> place(-500.0, 500.0);
	std::vector<WorldVector3> points{{1.0e300, 0.0, -1.0e300}};
	for (int index = 0; index < 2000; index++) {
		points.emplace_back(place(random), place(random), place(random));
	}
	InterestGrid grid;
	grid.rebuild(60.0, points);
	for (int query = 0; query < 50; query++) {
		const WorldVector3 center(place(random), place(random), place(random));
		std::vector<int> visits(points.size());
		size_t examined = 0;
		grid.visitNear(center, [&](size_t index) {
			visits[index]++;
			examined++;
		});
		for (size_t index = 0; index < points.size(); index++) {
			EXPECT_LE(visits[index], 1);
			if (glm::length(points[index] - center) <= 60.0) EXPECT_EQ(visits[index], 1);
		}
		EXPECT_LT(examined, 200u) << "the grid saved nothing";
	}
	EXPECT_THROW(grid.rebuild(0.0, points), std::invalid_argument);
}

TEST_F(NetReplication, PlayersReceiveOnlyWhatIsNear) {
	Machine& server = add();
	Machine& ada = add();
	Machine& bob = add();
	settings.viewDistance = 50.0f;
	host();
	join(ada);
	run(0.5);
	join(bob);
	run(0.5);
	WorldObject* adas = server.replication().spawn("actor", WorldVector3(0.0), {1, 0, 0, 0}, 1);
	WorldObject* treasure = server.replication().spawn("actor", WorldVector3(500.0, 0.0, 0.0));
	WorldObject* tower = server.replication().spawn("actor", WorldVector3(-900.0, 0.0, 0.0));
	server.replication().setViewDistance(tower, 0.0f);
	const uint32_t treasureId = idOf(treasure);
	run(0.5);
	EXPECT_NE(ada.replication().find(idOf(adas)), nullptr);
	EXPECT_NE(ada.replication().find(idOf(tower)), nullptr);
	EXPECT_EQ(ada.replication().find(treasureId), nullptr) << "a cheat could reveal it";
	EXPECT_EQ(bob.replication().count(), 1u) << "a player without an object sees the tower only";
	EXPECT_EQ(server.replication().visibleCount(1), 2u);

	// Enters at 50 m, leaves at 55 m, and stays between the two.
	const auto standAt = [&](double x) {
		adas->setWorldPosition(WorldVector3(x, 0.0, 0.0));
		run(0.3);
		return ada.replication().find(treasureId) != nullptr;
	};
	EXPECT_FALSE(standAt(448.0));
	EXPECT_TRUE(standAt(451.0));
	EXPECT_TRUE(standAt(447.0));
	EXPECT_FALSE(standAt(444.0));

	server.replication().setViewpoint(2, WorldVector3(500.0, 10.0, 0.0));
	run(0.3);
	EXPECT_NE(bob.replication().find(treasureId), nullptr);
	server.replication().setViewpoint(2, std::nullopt);
	run(0.3);
	EXPECT_EQ(bob.replication().find(treasureId), nullptr);

	// The last object with a view distance vanishes while a player looks around.
	server.replication().setViewDistance(adas, 0.0f);
	server.replication().despawn(treasure);
	run(0.3);
	EXPECT_EQ(ada.replication().count(), 2u);

	EXPECT_THROW(server.replication().setViewDistance(tower, -1.0f), std::invalid_argument);
	EXPECT_THROW(server.replication().setViewDistance(nullptr, 1.0f), std::invalid_argument);
	EXPECT_THROW(server.replication().setViewpoint(1, WorldVector3(NAN)), std::invalid_argument);
}

TEST_F(NetReplication, ReturningObjectsAreCurrentDespiteLoss) {
	Machine& server = add({0.05, 0.08, 0.25, 0.1});
	Machine& client = add({0.05, 0.08, 0.25, 0.1});
	settings.viewDistance = 20.0f;
	host();
	join(client);
	run(5.0);
	WorldObject* own = server.replication().spawn("actor", WorldVector3(0.0), {1, 0, 0, 0}, 1);
	std::vector<WorldObject*> actors;
	for (int index = 0; index < 60; index++) {
		actors.push_back(server.replication().spawn("actor", WorldVector3(index * 3.0, 0.0, 5.0)));
	}
	std::mt19937 random(5);
	// Back and forth, so that spawns, despawns, and updates overtake one another.
	const double start = now;
	run(20.0, [&] {
		own->setWorldPosition(WorldVector3(90.0 + 80.0 * std::sin((now - start) * 3.0), 0.0, 0.0));
		component<NetProbeComponent>(actors[random() % actors.size()])->health =
				static_cast<int32_t>(random());
	});
	own->setWorldPosition(WorldVector3(90.0, 0.0, 0.0));
	run(4.0);
	EXPECT_EQ(client.ending, "");
	size_t near = 0;
	for (WorldObject* actor : actors) {
		WorldObject* copy = client.replication().find(idOf(actor));
		const double distance = glm::length(actor->getWorldPosition() - own->getWorldPosition());
		if (distance <= 20.0) EXPECT_NE(copy, nullptr);
		if (distance > 22.0) EXPECT_EQ(copy, nullptr);
		if (copy == nullptr) continue;
		near++;
		EXPECT_EQ(component<NetProbeComponent>(copy)->health,
				component<NetProbeComponent>(actor)->health);
	}
	EXPECT_GE(near, 12u);
	EXPECT_EQ(client.replication().count(), near + 1);
}

TEST_F(NetReplication, ACrowdedServerKeepsItsTick) {
	constexpr int kPlayers = 32;
	constexpr int kObjects = 500;
	Machine& server = add();
	for (int player = 0; player < kPlayers; player++) add();
	settings.maxPlayers = kPlayers + 1;
	settings.viewDistance = 60.0f;
	host();
	for (int player = 1; player <= kPlayers; player++) join(*machines[static_cast<size_t>(player)]);
	run(1.0);
	ASSERT_EQ(server.system.session().roster().size(), kPlayers + 1u);

	std::mt19937 random(3);
	std::vector<WorldObject*> actors;
	for (uint32_t index = 0; index < kObjects; index++) {
		const uint32_t owner = index < kPlayers ? index + 1 : kHostPeerId;
		actors.push_back(server.replication().spawn("actor",
				WorldVector3(random() % 400, 0.0, random() % 400), {1, 0, 0, 0}, owner));
	}
	run(0.5);
	const uint64_t updatesBefore = server.replication().totals().updates;
	const uint64_t bytesBefore = server.system.session().stats(1)->bytesSent;
	double worst = 0.0;
	double total = 0.0;
	int ticks = 0;
	for (; ticks < 60; ticks++) {
		now += 1.0 / 30.0;
		for (WorldObject* actor : actors) {
			actor->setWorldPosition(actor->getWorldPosition() + WorldVector3(0.02, 0.0, 0.01));
		}
		for (auto& machine : machines) machine->system.receive(now);
		const auto begin = std::chrono::steady_clock::now();
		server.system.transmit(now, now);
		const std::chrono::duration<double, std::milli> spent =
				std::chrono::steady_clock::now() - begin;
		worst = std::max(worst, spent.count());
		total += spent.count();
		for (auto& machine : machines) {
			if (machine.get() != &server) machine->system.transmit(now, now);
		}
	}
	const double updates =
			static_cast<double>(server.replication().totals().updates - updatesBefore);
	const double bytes =
			static_cast<double>(server.system.session().stats(1)->bytesSent - bytesBefore);
	std::printf("tick mean %.2f ms, worst %.2f ms; %.0f updates per tick; %.1f KB/s per player\n",
			total / ticks, worst, updates / ticks, bytes / 2.0 / 1024.0);
	RecordProperty("meanTickMilliseconds", std::to_string(total / ticks));
	// Everything in sight must fit; the time is generous for unoptimized builds.
	EXPECT_GT(updates / ticks, 300.0);
	EXPECT_LT(total / ticks, 25.0);
	EXPECT_LT(bytes / 2.0, 128.0 * 1024.0);
}

TEST(SnapshotInterpolator, KeepsUnchangedValuesExactly) {
	SnapshotInterpolator motion;
	NetPose pose;
	pose.position = WorldVector3(0.1, 1234.7, -0.3);
	pose.rotation = glm::normalize(Quaternion(0.3f, 0.1f, 0.7f, 0.2f));
	pose.scale = Vector3(0.7f, 0.25f, 1.4f);
	motion.push(1.0, pose);
	motion.push(2.0, pose);
	for (double time = 1.0; time < 2.0; time += 0.0137) {
		NetPose shown;
		ASSERT_TRUE(motion.sample(time, shown));
		EXPECT_EQ(shown.position, pose.position);
		EXPECT_EQ(shown.rotation, pose.rotation);
		EXPECT_EQ(shown.scale, pose.scale);
	}
}

TEST(SnapshotInterpolator, BlendsHoldsAndJumps) {
	SnapshotInterpolator motion;
	NetPose pose;
	EXPECT_FALSE(motion.sample(0.0, pose));
	const auto at = [](double x) {
		NetPose placed;
		placed.position.x = x;
		return placed;
	};
	motion.push(1.0, at(0.0));
	motion.push(2.0, at(10.0));
	motion.push(1.5, at(99.0));	 // late: ignored
	ASSERT_TRUE(motion.sample(0.5, pose));
	EXPECT_EQ(pose.position.x, 0.0);
	motion.sample(1.25, pose);
	EXPECT_NEAR(pose.position.x, 2.5, 1e-9);
	motion.sample(3.0, pose);
	EXPECT_EQ(pose.position.x, 10.0);

	motion.holdUntil(4.0);	// at rest until 4, then under way
	motion.push(5.0, at(20.0));
	motion.sample(3.9, pose);
	EXPECT_EQ(pose.position.x, 10.0);
	motion.sample(4.5, pose);
	EXPECT_NEAR(pose.position.x, 15.0, 1e-9);

	SnapshotInterpolator absurd;
	absurd.push(-1.7e308, at(1.0));
	absurd.push(1.7e308, at(1.0));
	ASSERT_TRUE(absurd.sample(1.0e308, pose));
	EXPECT_EQ(pose.position.x, 1.0) << "neither infinite nor undefined";

	motion.push(5.1, at(5000.0));
	motion.sample(5.05, pose);
	EXPECT_EQ(pose.position.x, 20.0);
	motion.sample(5.1, pose);
	EXPECT_EQ(pose.position.x, 5000.0);
}

TEST(NetField, RefusesUnsuitableDeclarations) {
	ComponentDescriptor descriptor;
	ComponentMetaBuilder<NetProbeComponent> builder(descriptor);
	EXPECT_THROW(builder.replicated(), std::logic_error);
	builder.field("health", &NetProbeComponent::health);
	EXPECT_THROW(builder.replicated(NetQuant{0.0f, 1.0f, 0.1f}), std::invalid_argument);
	builder.field("heat", &NetProbeComponent::heat);
	EXPECT_THROW(builder.replicated(NetQuant{1.0f, 0.0f, 0.1f}), std::invalid_argument);
	builder.replicated(NetQuant{0.0f, 10.0f, 0.5f});

	NetProbeComponent probe;
	const NetFieldCodec& codec = *descriptor.fields.back().net;
	uint32_t word = 5;
	probe.heat = std::numeric_limits<float>::infinity();
	EXPECT_FALSE(codec.capture(probe, &word));
	EXPECT_EQ(word, 5u);
	probe.heat = 25.0f;
	EXPECT_TRUE(codec.capture(probe, &word));
	EXPECT_TRUE(codec.apply(probe, &word));
	EXPECT_NEAR(probe.heat, 10.0f, 1e-4f);
	word = 0xffffffffu;
	EXPECT_FALSE(codec.apply(probe, &word));
}
