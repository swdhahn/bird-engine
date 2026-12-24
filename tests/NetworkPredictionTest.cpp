#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "events/EventBus.h"
#include "network/NetworkSystem.h"
#include "network/replication/InputQueue.h"
#include "network/replication/NetworkIdentityComponent.h"
#include "network/socket/MemoryHub.h"
#include "network/socket/NetSimulator.h"
#include "physics/CharacterControllerComponent.h"
#include "physics/PhysicsServer.h"
#include "physics/PhysicsWorld.h"
#include "physics/RigidBodyComponent.h"
#include "scene/Scene.h"
#include "serialization/BuiltinComponents.h"
#include "serialization/ComponentRegistry.h"
#include "serialization/PrefabManager.h"

using namespace bird;

namespace {

constexpr float kStep = 1.0f / 60.0f;
constexpr float kSpeed = 5.0f;

struct WalkInput {
	float x = 0.0f;
	float z = 0.0f;
	bool jump = false;

	void write(BitWriter& writer) const {
		axis().write(writer, x);
		axis().write(writer, z);
		writer.boolean(jump);
	}
	bool read(BitReader& reader) {
		return axis().read(reader, x) && axis().read(reader, z) && reader.boolean(jump);
	}
	static const QuantizedRange& axis() {
		static const QuantizedRange range(-1.0f, 1.0f, 0.01f);
		return range;
	}
};

/** What the player at the keyboard does now. */
std::function<WalkInput()> keyboard;
int soundsPlayed = 0;

class WalkerInput : public PlayerInputComponent<WalkInput> {
   protected:
	WalkInput sampleInput() override {
		return keyboard ? keyboard() : WalkInput();
	}
	void simulate(const WalkInput& input, float) override {
		for (const auto& component : world_object()->getComponents()) {
			auto* character = dynamic_cast<CharacterControllerComponent*>(component.get());
			if (character == nullptr) continue;
			character->setMoveVelocity(Vector3(input.x, 0.0f, input.z) * kSpeed);
			if (input.jump && character->jump(5.0f) && !isReplaying()) soundsPlayed++;
		}
	}
};

CharacterControllerComponent* characterOf(WorldObject* object) {
	for (const auto& component : object->getComponents()) {
		if (auto* found = dynamic_cast<CharacterControllerComponent*>(component.get())) {
			return found;
		}
	}
	return nullptr;
}

_own<WorldObject> box(const Vector3& halfExtents, const WorldVector3& position) {
	auto object = _own_mk<WorldObject>();
	RigidBodySettings settings;
	settings.motionType = MotionType::Static;
	object->addComponent(_own_mk<RigidBodyComponent>(CollisionShape::box(halfExtents), settings));
	object->setWorldPosition(position);
	return object;
}

struct Machine {
	Machine(MemoryHub& hub, const NetConditions& conditions, uint32_t seed)
		: plug(hub.open()), socket(*plug, conditions, seed), system(events, socket) {
		scene.init(nullptr);
		scene.addChild(box(Vector3(200.0f, 1.0f, 200.0f), WorldVector3(0.0, -1.0, 0.0)));
		system.replication().setScene(&scene);
		events.subscribe("net.disconnected",
				[this](const EventPayload& payload) { ending = payload.getString("reason"); });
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

class NetPrediction : public ::testing::Test {
   protected:
	void SetUp() override {
		registerBuiltinComponents();
		auto& registry = ComponentRegistry::instance();
		if (!registry.isRegistered("WalkerInput")) {
			registry.registerComponent<WalkerInput>(
					"WalkerInput", [](ComponentMetaBuilder<WalkerInput>&) {});
		}
		PrefabManager::get()->clear();
		WorldObject walker;
		walker.addComponent(_own_mk<CharacterControllerComponent>());
		walker.addComponent(_own_mk<WalkerInput>());
		PrefabManager::get()->registerPrefabFromEntity("walker", &walker);
		keyboard = nullptr;
		soundsPlayed = 0;
	}
	void TearDown() override {
		keyboard = nullptr;
		machines.clear();
		PrefabManager::get()->clear();
	}

	/** Starts a host and clients, and spawns a walker for the first client. */
	void start(size_t clients, const NetConditions& conditions) {
		for (size_t index = 0; index <= clients; index++) {
			machines.push_back(
					std::make_unique<Machine>(hub, conditions, static_cast<uint32_t>(index + 1)));
		}
		host().system.session().host(settings);
		if (!recording.empty() && recordHost) host().system.session().record(recording);
		const NetEndpoint address = host().socket.localEndpoint();
		const std::string text = address.toString();
		JoinSettings join;
		join.host = text.substr(1, text.find(']') - 1);
		join.port = address.port;
		for (size_t index = 1; index <= clients; index++) {
			machines[index]->system.session().join(join);
			if (!recording.empty() && !recordHost && index == 1) {
				player().system.session().record(recording);
			}
			run(3.0);
			ASSERT_TRUE(machines[index]->system.session().active());
		}
		spawnFrame = frames;
		truth = spawnWalker(player().system.session().localPeerId());
		run(1.0);
		mine = copyOn(player());
		ASSERT_NE(mine, nullptr);
	}

	/** A script would do this; hence a replay of the host must repeat the call. */
	WorldObject* spawnWalker(uint32_t owner) {
		return host().replication().spawn(
				"walker", WorldVector3(0.0, 0.05, 0.0), {1, 0, 0, 0}, owner);
	}

	Machine& host() {
		return *machines[0];
	}
	Machine& player() {
		return *machines[1];
	}
	WorldObject* copyOn(Machine& machine) {
		for (const auto& child : machine.scene.getChildren()) {
			if (characterOf(child.get()) != nullptr) return child.get();
		}
		return nullptr;
	}

	/** One frame per fixed step. */
	template <typename EachFrame>
	void run(double seconds, EachFrame eachFrame) {
		for (const double end = now + seconds; now < end; now += kStep) {
			for (auto& machine : machines) {
				machine->socket.update(now);
				machine->system.receive(now);
				machine->replication().beforeStep(kStep);
			}
			physics.step(kStep);
			for (auto& machine : machines) {
				machine->replication().afterStep();
				machine->events.dispatchQueued();
				machine->system.transmit(now, now);
			}
			frames++;
			eachFrame();
		}
	}
	void run(double seconds) {
		run(seconds, [] {});
	}

	PhysicsServer physics{PhysicsServerSettings{8 * 1024 * 1024, 2}};
	MemoryHub hub;
	std::vector<std::unique_ptr<Machine>> machines;
	ServerSettings settings;
	double now = 1000.0;
	WorldObject* truth = nullptr;
	WorldObject* mine = nullptr;
	/** Unless empty, start() records the host or the first client. */
	std::string recording;
	bool recordHost = false;
	size_t frames = 0;
	size_t spawnFrame = 0;
};

constexpr NetConditions kGoodLink{0.05, 0.0, 0.0, 0.0};
constexpr NetConditions kBadLink{0.1, 0.02, 0.05, 0.01};

double distance(WorldObject* left, WorldObject* right) {
	return glm::length(left->getWorldPosition() - right->getWorldPosition());
}

}  // namespace

TEST_F(NetPrediction, InputActsAtOnceAndNeedsNoCorrection) {
	start(1, kGoodLink);
	keyboard = [] { return WalkInput{1.0f, 0.0f, false}; };
	run(kStep * 1.5);
	EXPECT_GT(mine->getWorldPosition().x, 0.05);
	EXPECT_LT(truth->getWorldPosition().x, 0.001) << "the input cannot have arrived";

	const uint64_t before = player().replication().correctionCount();
	run(3.0, [&] {
		const double angle = now * 2.0;
		const bool jump = std::fmod(now, 1.0) < 0.1;
		keyboard = [angle, jump] {
			return WalkInput{
					static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle)), jump};
		};
	});
	EXPECT_EQ(player().replication().correctionCount(), before);
	EXPECT_GT(soundsPlayed, 0);
	keyboard = nullptr;
	run(1.0);
	EXPECT_LT(distance(mine, truth), 0.01);
}

TEST_F(NetPrediction, StaysSmoothOnABadLink) {
	start(2, kBadLink);
	WorldObject* watched = copyOn(*machines[2]);
	ASSERT_NE(watched, nullptr);
	keyboard = [this] {
		const double angle = now;
		return WalkInput{
				static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle)), false};
	};
	run(1.0);
	auto* character = characterOf(mine);
	WorldVector3 shown = character->getInterpolatedPosition();
	double longest = 0.0;
	double apart = 0.0;
	run(10.0, [&] {
		const WorldVector3 next = character->getInterpolatedPosition();
		longest = std::max(longest, glm::length(next - shown));
		shown = next;
		apart = std::max(apart, distance(mine, truth));
	});
	EXPECT_LT(longest, 2.0 * kSpeed * kStep);
	EXPECT_LT(apart, 1.6) << "the host trails by its latency and input queue only";
	keyboard = nullptr;
	run(2.0);
	EXPECT_LT(distance(mine, truth), 0.01);
	EXPECT_LT(distance(watched, truth), 0.01);
}

TEST_F(NetPrediction, TheHostHasTheLastWord) {
	start(1, kGoodLink);
	// The player walks through a wall that only the host has.
	host().scene.addChild(box(Vector3(0.5f, 3.0f, 50.0f), WorldVector3(3.0, 0.0, 0.0)));
	keyboard = [] { return WalkInput{1.0f, 0.0f, false}; };
	run(3.0);
	EXPECT_LT(truth->getWorldPosition().x, 2.5);
	EXPECT_LT(mine->getWorldPosition().x, 3.3);
	EXPECT_GT(player().replication().correctionCount(), 10u);

	// Cheating by moving the object, or its character, changes nothing.
	keyboard = nullptr;
	mine->setWorldPosition(WorldVector3(50.0, 0.0, 50.0));
	run(1.0);
	EXPECT_LT(distance(mine, truth), 0.01);
	EXPECT_LT(truth->getWorldPosition().x, 2.5);

	// A push on the host arrives as a correction.
	characterOf(truth)->addImpulse(Vector3(-400.0f, 300.0f, 0.0f));
	const double before = truth->getWorldPosition().x;
	run(2.0);
	EXPECT_LT(truth->getWorldPosition().x, before - 0.3);
	EXPECT_LT(distance(mine, truth), 0.01);
}

TEST_F(NetPrediction, ReplaysMakeNoSound) {
	start(1, kGoodLink);
	keyboard = [this] { return WalkInput{0.0f, 0.0f, std::fmod(now, 2.0) < kStep}; };
	run(6.0, [&] {
		// Constant pushes force replays, including those that contain a jump.
		characterOf(truth)->addImpulse(Vector3(3.0f, 0.0f, 0.0f));
	});
	EXPECT_GT(player().replication().correctionCount(), 50u);
	EXPECT_LE(soundsPlayed, 8) << "three jumps, once per machine, and a spare each";
}

TEST_F(NetPrediction, ASilentPlayerStopsWalking) {
	start(1, kGoodLink);
	keyboard = [] { return WalkInput{1.0f, 0.0f, false}; };
	run(1.0);
	player().socket.setConditions({0.05, 0.0, 1.0, 0.0});
	run(1.0);
	const double stopped = truth->getWorldPosition().x;
	run(2.0);
	EXPECT_NEAR(truth->getWorldPosition().x, stopped, 0.01);
	player().socket.setConditions(kGoodLink);
	run(1.0);
	EXPECT_GT(truth->getWorldPosition().x, stopped + 1.0);
}

TEST_F(NetPrediction, OnlyTheOwnerSteers) {
	start(2, kGoodLink);
	Machine& stranger = *machines[2];
	uint8_t buffer[64];
	BitWriter writer(buffer, sizeof(buffer));
	writer.bits(3, 8);	// inputs
	writer.varU32(1);	// the first player's walker
	writer.bits(1000000, 32);
	writer.bits(0, 32);	 // display time
	writer.bits(0, 32);
	writer.bits(0, 3);
	writer.boolean(false);
	writer.bits(17, 9);
	WalkInput{1.0f, 0.0f, false}.write(writer);
	ASSERT_LE(writer.bitCount(), sizeof(buffer) * 8);
	run(1.0, [&] {
		stranger.system.session().sendReplication(
				kHostPeerId, NetChannel::Unreliable, buffer, writer.byteCount());
	});
	EXPECT_LT(std::fabs(truth->getWorldPosition().x), 0.01);
	EXPECT_TRUE(stranger.system.session().active());
}

TEST_F(NetPrediction, DamagedInputRemovesOnlyItsSender) {
	start(2, kGoodLink);
	Machine& stranger = *machines[2];
	std::mt19937 random(5);
	for (int message = 0; message < 200 && stranger.system.session().active(); message++) {
		std::vector<uint8_t> bytes(1 + random() % 60);
		for (uint8_t& byte : bytes) byte = static_cast<uint8_t>(random());
		bytes[0] = static_cast<uint8_t>(random() % 6);
		stranger.system.session().sendReplication(
				kHostPeerId, NetChannel::Reliable, bytes.data(), bytes.size());
		run(kStep);
	}
	run(0.5);
	EXPECT_EQ(stranger.ending, "invalid input");
	EXPECT_TRUE(player().system.session().active());
	EXPECT_EQ(host().replication().count(), 1u);
}

TEST_F(NetPrediction, TheHostSteersItsOwnObjects) {
	machines.push_back(std::make_unique<Machine>(hub, kGoodLink, 1));
	WorldObject* walker = host().replication().spawn("walker", WorldVector3(0.0, 0.05, 0.0));
	keyboard = [] { return WalkInput{0.0f, 1.0f, false}; };
	run(1.0);
	EXPECT_NEAR(walker->getWorldPosition().z, kSpeed, 0.5);
}

TEST_F(NetPrediction, ARestoredCharacterRepeatsItsPath) {
	machines.push_back(std::make_unique<Machine>(hub, kGoodLink, 1));
	WorldObject* walker = host().replication().spawn("walker", WorldVector3(0.0, 0.05, 0.0));
	auto* character = characterOf(walker);
	run(0.5);
	int contacts = 0;
	character->setOnContactBegin([&](const ContactEvent&) { contacts++; });
	character->setMoveVelocity(Vector3(3.0f, 0.0f, 0.0f));
	const auto walk = [&](int step) {
		character->setMoveVelocity(Vector3(3.0f, 0.0f, std::sin(step * 0.1f)));
		if (step == 10) character->jump(4.0f);
	};
	const CharacterState start = character->saveState();
	std::vector<WorldVector3> path;
	for (int step = 0; step < 90; step++) {
		walk(step);
		physics.step(kStep);
		path.push_back(walker->getWorldPosition());
	}
	const int genuine = contacts;
	character->restoreState(start);
	for (int step = 0; step < 90; step++) {
		walk(step);
		character->_resimulate(kStep);
		ASSERT_LT(glm::length(walker->getWorldPosition() - path[step]), 0.001) << step;
	}
	EXPECT_EQ(contacts, genuine);
}

TEST(InputQueue, OrdersFillsAndDiscards) {
	const auto input = [](uint8_t value) {
		NetInput made;
		made.bytes[0] = value;
		made.bitCount = 8;
		return made;
	};
	InputQueue queue;
	NetInput out[InputQueue::kMaxTaken];
	EXPECT_EQ(queue.take(out), 0u);
	queue.push(2, input(2));
	queue.push(1, input(1));
	EXPECT_EQ(queue.take(out), 0u) << "still filling";
	EXPECT_EQ(queue.starvedSteps(), 2u);
	queue.push(4, input(4));  // 3 was lost
	queue.push(2, input(99));
	for (const uint8_t expected : {1, 2, 4}) {
		ASSERT_EQ(queue.take(out), 1u);
		EXPECT_EQ(out[0], input(expected));
		EXPECT_EQ(queue.lastTaken(), expected);
	}
	EXPECT_EQ(queue.starvedSteps(), 0u);
	queue.push(3, input(3));  // too late
	EXPECT_EQ(queue.take(out), 0u);
	EXPECT_EQ(queue.lastTaken(), 4u);
}

TEST(InputQueue, ShedsDelayWithoutGrantingSpeed) {
	InputQueue queue;
	NetInput out[InputQueue::kMaxTaken];
	uint32_t sequence = 0;
	for (int count = 0; count < 10; count++) queue.push(++sequence, NetInput());
	for (int step = 0; step < 600; step++) {
		queue.push(++sequence, NetInput());
		queue.take(out);
	}
	EXPECT_LE(sequence - queue.lastTaken(), 4u);

	// Three times too many inputs act barely faster than real time.
	size_t taken = 0;
	for (int step = 0; step < 600; step++) {
		for (int count = 0; count < 3; count++) queue.push(++sequence, NetInput());
		taken += queue.take(out);
	}
	EXPECT_LE(taken, 680u);
}

TEST(QuantizedRange, KeepsZeroOfASymmetricRange) {
	for (const float precision : {0.1f, 0.01f, 0.001f, 0.0001f}) {
		const QuantizedRange range(-1.0f, 1.0f, precision);
		EXPECT_EQ(range.decode(range.encode(0.0f)), 0.0f) << precision;
	}
}

TEST_F(NetPrediction, RewindingHitsWhatThePlayerSaw) {
	// Two targets run across the view, a character and a physics body.
	WorldObject runner;
	runner.addComponent(_own_mk<CharacterControllerComponent>());
	PrefabManager::get()->registerPrefabFromEntity("runner", &runner);
	RigidBodySettings carried;
	carried.motionType = MotionType::Kinematic;
	WorldObject crate;
	crate.addComponent(_own_mk<RigidBodyComponent>(CollisionShape::box(Vector3(0.3f)), carried));
	PrefabManager::get()->registerPrefabFromEntity("crate", &crate);
	settings.maxRewind = 0.5f;
	start(1, kBadLink);
	keyboard = [] { return WalkInput{}; };	// reports what is on display

	const uint32_t shooter = player().system.session().localPeerId();
	const struct {
		const char* prefab;
		double depth;
		float height;
	} targets[] = {{"runner", 20.0, 0.9f}, {"crate", 40.0, 0.0f}};
	WorldObject* real[2];
	uint32_t ids[2];
	for (int index = 0; index < 2; index++) {
		real[index] = host().replication().spawn(targets[index].prefab,
				WorldVector3(-30.0, index == 0 ? 0.05 : 0.5, targets[index].depth));
		ids[index] = NetworkIdentityComponent::find(*real[index])->getNetId();
	}
	const float speed = 8.0f;
	const double begun = now;
	const auto drive = [&] {
		characterOf(real[0])->setMoveVelocity(Vector3(speed, 0.0f, 0.0f));
		real[1]->setWorldPosition(WorldVector3(-30.0 + (now - begun) * speed, 0.5, 40.0));
	};
	run(2.0, drive);

	PhysicsWorld* world = host().scene.getPhysicsWorld();
	int fairHits[2] = {};
	int plainHits[2] = {};
	int shots = 0;
	// What was displayed at each moment: a shot arrives half a round trip later.
	std::deque<std::array<WorldVector3, 2>> displayed;
	const auto shoot = [&](int index, const WorldVector3& aim) {
		const WorldVector3 from(aim.x, aim.y + targets[index].height, targets[index].depth - 5.0);
		const auto hit = world->raycast(from, Vector3(0.0f, 0.0f, 1.0f), 10.0f);
		return hit && hit->object == real[index];
	};
	run(4.0, [&] {
		drive();
		displayed.push_back({player().replication().find(ids[0])->getWorldPosition(),
				player().replication().find(ids[1])->getWorldPosition()});
		// The link takes 0.1 to 0.12 s, and transmission waits for the tick.
		if (displayed.size() <= 8) return;
		const auto aim = displayed.front();
		displayed.pop_front();
		shots++;
		for (int index = 0; index < 2; index++) {
			const WorldVector3 before = real[index]->getWorldPosition();
			plainHits[index] += shoot(index, aim[static_cast<size_t>(index)]) ? 1 : 0;
			host().replication().rewind(shooter, [&] {
				fairHits[index] += shoot(index, aim[static_cast<size_t>(index)]) ? 1 : 0;
				EXPECT_EQ(real[index]->getWorldPosition(), before) << "transforms stay";
			});
			EXPECT_FALSE(shoot(index, aim[static_cast<size_t>(index)])) << "everything returned";
		}
	});
	for (int index = 0; index < 2; index++) {
		EXPECT_EQ(plainHits[index], 0) << "the target has long moved on";
		EXPECT_GT(fairHits[index], shots * 9 / 10) << targets[index].prefab;
	}
}

class NetRecording : public NetPrediction, public ::testing::WithParamInterface<bool> {
   protected:
	void SetUp() override {
		NetPrediction::SetUp();
		const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
		recording = (std::filesystem::temp_directory_path() /
					 ("bird-replay" + std::to_string(stamp)))
							.string();
		recordHost = GetParam();
	}
	void TearDown() override {
		NetPrediction::TearDown();
		std::filesystem::remove(recording);
		std::filesystem::remove(recording + ".key");
	}
};

TEST_P(NetRecording, AReplayRepeatsEveryStep) {
	start(1, kBadLink);
	WorldObject* watched = recordHost ? truth : mine;
	std::vector<WorldVector3> path;
	run(4.0, [&] {
		const double angle = now * 2.0;
		const bool jump = std::fmod(now, 1.0) < 0.1;
		keyboard = [angle, jump] {
			return WalkInput{
					static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle)), jump};
		};
		path.push_back(watched->getWorldPosition());
	});
	keyboard = nullptr;	 // nobody plays during the replay
	const uint64_t corrections =
			(recordHost ? host() : player()).replication().correctionCount();
	machines.clear();

	machines.push_back(std::make_unique<Machine>(hub, kGoodLink, 9u));
	Machine& machine = *machines.front();
	NetSession& session = machine.system.session();
	session.replay(std::make_unique<SessionReplay>(recording));
	std::vector<WorldVector3> repeated;
	for (size_t frame = 0; session.replaying()->nextFrame(); frame++) {
		if (recordHost && frame == spawnFrame) spawnWalker(1);
		const double seconds = session.replaying()->seconds();
		machine.system.receive(seconds);
		machine.replication().beforeStep(kStep);
		physics.step(kStep);
		machine.replication().afterStep();
		machine.events.dispatchQueued();
		machine.system.transmit(seconds, seconds);
		if (WorldObject* object = copyOn(machine)) repeated.push_back(object->getWorldPosition());
	}
	ASSERT_GE(repeated.size(), path.size());
	repeated.erase(repeated.begin(), repeated.end() - static_cast<ptrdiff_t>(path.size()));
	for (size_t frame = 0; frame < path.size(); frame++) {
		ASSERT_EQ(repeated[frame], path[frame]) << "frame " << frame;
	}
	EXPECT_EQ(machine.replication().correctionCount(), corrections);
}

INSTANTIATE_TEST_SUITE_P(BothRoles, NetRecording, ::testing::Bool(),
		[](const auto& info) { return info.param ? "Host" : "Client"; });

TEST_F(NetPrediction, RewindingHasLimits) {
	settings.maxRewind = 0.2f;
	start(1, kBadLink);
	keyboard = [] { return WalkInput{}; };
	run(1.0);
	ReplicationSystem& replication = host().replication();
	const uint32_t shooter = player().system.session().localPeerId();
	const double serverNow = host().system.session().serverSeconds();
	// The true delay is about 0.3 s: more than this server grants.
	EXPECT_NEAR(replication.viewSeconds(shooter), serverNow - 0.2, 1.0e-6);
	EXPECT_EQ(replication.viewSeconds(kHostPeerId), serverNow);
	EXPECT_EQ(replication.viewSeconds(99), serverNow);

	replication.rewind(shooter, [&] {
		EXPECT_THROW(replication.rewind(shooter, [] {}), std::logic_error);
	});
	EXPECT_THROW(replication.rewind(shooter, [] { throw std::runtime_error("query"); }),
			std::runtime_error);
	int runs = 0;
	replication.rewind(shooter, [&] { runs++; });
	player().replication().rewind(kHostPeerId, [&] { runs++; });
	EXPECT_EQ(runs, 2);

	WorldObject* removed = replication.spawn("walker", WorldVector3(5.0, 0.05, 0.0));
	run(1.0, [&] { characterOf(removed)->setMoveVelocity(Vector3(5.0f, 0.0f, 0.0f)); });
	replication.rewind(shooter, [&] { replication.despawn(removed); });
	run(0.2);
}
