#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "events/EventBus.h"
#include "network/NetworkSystem.h"
#include "network/replication/PredictedBody.h"
#include "network/socket/MemoryHub.h"
#include "network/socket/NetSimulator.h"
#include "physics/PhysicsServer.h"
#include "physics/PhysicsWorld.h"
#include "physics/RigidBodyComponent.h"
#include "physics/VehicleComponent.h"
#include "scene/Scene.h"
#include "serialization/BuiltinComponents.h"
#include "serialization/ComponentRegistry.h"
#include "serialization/PrefabManager.h"

using namespace bird;

namespace {

constexpr float kStep = 1.0f / 60.0f;
constexpr NetConditions kBadLink{0.1, 0.01, 0.02, 0.0};

struct DriveInput {
	float throttle = 0.0f;
	float steering = 0.0f;
	float brake = 0.0f;

	void write(BitWriter& writer) const {
		range().write(writer, throttle);
		range().write(writer, steering);
		range().write(writer, brake);
	}
	bool read(BitReader& reader) {
		return range().read(reader, throttle) && range().read(reader, steering) &&
			   range().read(reader, brake);
	}
	static const QuantizedRange& range() {
		static const QuantizedRange value(-1.0f, 1.0f, 0.01f);
		return value;
	}
};

/** What the driver at the keyboard does now. */
std::function<DriveInput()> keyboard;

template <typename T>
T* component(WorldObject* object) {
	for (const auto& candidate : object->getComponents()) {
		if (auto* found = dynamic_cast<T*>(candidate.get())) return found;
	}
	return nullptr;
}

/** Runs within every simulated step, given whether it is a repetition. */
std::function<void(WorldObject*, bool)> duringStep;

/** Drives a vehicle, or pushes a plain body. */
class DriverInput : public PlayerInputComponent<DriveInput> {
   protected:
	DriveInput sampleInput() override {
		return keyboard ? keyboard() : DriveInput{0.0f, 0.0f, 1.0f};
	}
	void simulate(const DriveInput& input, float) override {
		if (duringStep) duringStep(world_object(), isReplaying());
		if (auto* vehicle = component<VehicleComponent>(world_object())) {
			vehicle->setControls(input.throttle, input.steering, input.brake);
		} else if (input.throttle != 0.0f) {
			component<RigidBodyComponent>(world_object())
					->applyForce(Vector3(input.steering, 0.0f, -input.throttle) * 2000.0f);
		}
	}
};

RigidBodySettings settings(MotionType type, float mass = 0.0f) {
	RigidBodySettings result;
	result.motionType = type;
	result.mass = mass;
	result.friction = type == MotionType::Static ? 1.0f : 0.5f;
	return result;
}

struct Machine {
	Machine(MemoryHub& hub, const NetConditions& conditions, uint32_t seed)
		: plug(hub.open()), socket(*plug, conditions, seed), system(events, socket) {
		scene.init(nullptr);
		addBox(Vector3(500.0f, 1.0f, 500.0f), WorldVector3(0.0, -1.0, 0.0),
				settings(MotionType::Static));
		system.replication().setScene(&scene);
	}
	RigidBodyComponent* addBox(const Vector3& halfExtents, const WorldVector3& position,
			const RigidBodySettings& body) {
		auto object = _own_mk<WorldObject>();
		auto made = _own_mk<RigidBodyComponent>(CollisionShape::box(halfExtents), body);
		RigidBodyComponent* raw = made.get();
		object->addComponent(std::move(made));
		object->setWorldPosition(position);
		scene.addChild(std::move(object));
		return raw;
	}

	EventBus events;
	std::unique_ptr<NetSocket> plug;
	NetSimulator socket;
	Scene scene;
	NetworkSystem system;
};

class NetVehicle : public ::testing::Test {
   protected:
	void SetUp() override {
		registerBuiltinComponents();
		auto& registry = ComponentRegistry::instance();
		if (!registry.isRegistered("DriverInput")) {
			registry.registerComponent<DriverInput>(
					"DriverInput", [](ComponentMetaBuilder<DriverInput>&) {});
		}
		PrefabManager::get()->clear();
		WorldObject car;
		car.addComponent(_own_mk<RigidBodyComponent>(
				CollisionShape::box(Vector3(0.9f, 0.3f, 2.0f)),
				settings(MotionType::Dynamic, 1200.0f)));
		VehicleSettings drivetrain;
		drivetrain.engineTorque = 250.0f;
		auto vehicle = _own_mk<VehicleComponent>(drivetrain);
		for (const float z : {-1.4f, 1.4f}) {
			for (const float x : {-0.9f, 0.9f}) {
				VehicleWheel wheel;
				wheel.position = Vector3(x, -0.4f, z);
				wheel.driven = true;
				wheel.maxSteerDegrees = z < 0.0f ? 30.0f : 0.0f;
				vehicle->addWheel(wheel);
			}
		}
		car.addComponent(std::move(vehicle));
		car.addComponent(_own_mk<DriverInput>());
		PrefabManager::get()->registerPrefabFromEntity("car", &car);
		WorldObject sled;
		sled.addComponent(_own_mk<RigidBodyComponent>(CollisionShape::box(Vector3(0.5f)),
				settings(MotionType::Dynamic, 200.0f)));
		sled.addComponent(_own_mk<DriverInput>());
		PrefabManager::get()->registerPrefabFromEntity("sled", &sled);
		keyboard = nullptr;
	}
	void TearDown() override {
		keyboard = nullptr;
		machines.clear();
		PrefabManager::get()->clear();
	}

	/** Starts a host and two clients, and gives the first client an object. */
	void start(const std::string& prefab, const NetConditions& conditions) {
		for (uint32_t index = 0; index < 3; index++) {
			machines.push_back(std::make_unique<Machine>(hub, conditions, index + 1));
		}
		machines[0]->system.session().host(ServerSettings());
		const NetEndpoint address = machines[0]->socket.localEndpoint();
		const std::string text = address.toString();
		JoinSettings join;
		join.host = text.substr(1, text.find(']') - 1);
		join.port = address.port;
		machines[1]->system.session().join(join);
		machines[2]->system.session().join(join);
		run(3.0);
		ASSERT_TRUE(machines[1]->system.session().active());
		ASSERT_TRUE(machines[2]->system.session().active());
		truth = machines[0]->system.replication().spawn(prefab, WorldVector3(0.0, 0.8, 0.0),
				{1, 0, 0, 0}, machines[1]->system.session().localPeerId());
		run(2.0);
		mine = copyOn(1);
		watched = copyOn(2);
		ASSERT_NE(mine, nullptr);
		ASSERT_NE(watched, nullptr);
	}

	WorldObject* copyOn(size_t machine) {
		for (const auto& child : machines[machine]->scene.getChildren()) {
			if (component<DriverInput>(child.get()) != nullptr) return child.get();
		}
		return nullptr;
	}

	/** One frame per fixed step. */
	void run(double seconds, const std::function<void()>& eachFrame = [] {}) {
		for (const double end = now + seconds; now < end; now += kStep) {
			for (auto& machine : machines) {
				machine->socket.update(now);
				machine->system.receive(now);
				machine->system.replication().beforeStep(kStep);
			}
			physics.step(kStep);
			for (auto& machine : machines) {
				machine->system.replication().afterStep();
				machine->events.dispatchQueued();
				machine->system.transmit(now, now);
			}
			eachFrame();
		}
	}
	ReplicationSystem& player() {
		return machines[1]->system.replication();
	}

	PhysicsServer physics{PhysicsServerSettings{8 * 1024 * 1024, 2}};
	MemoryHub hub;
	std::vector<std::unique_ptr<Machine>> machines;
	double now = 1000.0;
	WorldObject* truth = nullptr;
	WorldObject* mine = nullptr;
	WorldObject* watched = nullptr;
};

double distance(WorldObject* left, WorldObject* right) {
	return glm::length(left->getWorldPosition() - right->getWorldPosition());
}

}  // namespace

TEST_F(NetVehicle, SteersWithinOneStepAndAgreesAfterwards) {
	start("car", kBadLink);
	EXPECT_EQ(component<RigidBodyComponent>(mine)->getMotionType(), MotionType::Dynamic);
	EXPECT_EQ(component<RigidBodyComponent>(watched)->getMotionType(), MotionType::Kinematic);
	auto* vehicle = component<VehicleComponent>(mine);
	keyboard = [] { return DriveInput{1.0f, 0.0f, 0.0f}; };
	run(2.0);
	EXPECT_GT(vehicle->getForwardSpeed(), 5.0f);
	EXPECT_EQ(vehicle->getWheelRotation(0).y, 0.0f);

	keyboard = [] { return DriveInput{0.5f, 1.0f, 0.0f}; };
	run(kStep * 0.5);
	const Vector3 axle = vehicle->getWheelRotation(0) * Vector3(1.0f, 0.0f, 0.0f);
	EXPECT_NEAR(axle.z, std::sin(glm::radians(30.0f)), 0.01f) << "the wheel turned at once";

	auto* body = component<RigidBodyComponent>(mine);
	WorldVector3 shown = body->getInterpolatedPosition();
	double longest = 0.0;
	run(10.0, [&] {
		const float steering = std::sin(static_cast<float>(now));
		keyboard = [steering] { return DriveInput{0.6f, steering, 0.0f}; };
		const WorldVector3 next = body->getInterpolatedPosition();
		longest = std::max(longest, glm::length(next - shown) -
											1.5 * kStep * glm::length(body->getLinearVelocity()));
		shown = next;
	});
	std::printf("corrections %llu, longest excess %.3f m, driven %.1f m\n",
			static_cast<unsigned long long>(player().correctionCount()), longest,
			glm::length(shown));
	EXPECT_LT(longest, 0.25) << "corrections glide";
	EXPECT_LT(distance(mine, truth), 6.0) << "the host trails by its latency only";
	EXPECT_GT(std::fabs(component<VehicleComponent>(watched)->getWheelRotation(2).x), 0.0f);

	keyboard = nullptr;
	run(6.0);
	EXPECT_LT(glm::length(component<RigidBodyComponent>(truth)->getLinearVelocity()), 0.05f);
	EXPECT_NEAR(component<VehicleComponent>(truth)->getForwardSpeed(), 0.0f, 0.01f);
	EXPECT_LT(distance(mine, truth), 0.011);
	EXPECT_LT(distance(watched, truth), 0.011);
	const uint64_t settled = player().correctionCount();
	run(2.0);
	EXPECT_EQ(player().correctionCount(), settled) << "a parked car needs no corrections";
}

TEST_F(NetVehicle, HitsWhatTheHostAloneMoves) {
	start("car", kBadLink);
	// The host pushes the crate; the player's machine learns of that later.
	WorldObject crate;
	crate.addComponent(_own_mk<RigidBodyComponent>(
			CollisionShape::box(Vector3(0.7f)), settings(MotionType::Dynamic, 300.0f)));
	PrefabManager::get()->registerPrefabFromEntity("crate", &crate);
	WorldObject* pushed = machines[0]->system.replication().spawn(
			"crate", WorldVector3(0.0, 0.75, -15.0), {1, 0, 0, 0});
	run(1.0);
	keyboard = [] { return DriveInput{0.8f, 0.0f, 0.0f}; };
	run(5.0);
	EXPECT_LT(pushed->getWorldPosition().z, -17.0);
	EXPECT_LT(truth->getWorldPosition().z, -14.0);
	EXPECT_GT(player().correctionCount(), 0u);
	keyboard = nullptr;
	run(5.0);
	EXPECT_LT(distance(mine, truth), 0.02);
}

TEST_F(NetVehicle, PredictsABodyWithoutAVehicle) {
	start("sled", kBadLink);
	keyboard = [] { return DriveInput{1.0f, 0.0f, 0.0f}; };
	run(kStep * 1.5);
	EXPECT_LT(mine->getWorldPosition().z, -0.001) << "the push acts at once";
	EXPECT_GT(truth->getWorldPosition().z, -0.0001);
	run(2.0, [&] {
		const float side = std::sin(static_cast<float>(now) * 3.0f);
		keyboard = [side] { return DriveInput{1.0f, side, 0.0f}; };
	});
	EXPECT_LT(truth->getWorldPosition().z, -3.0);
	keyboard = nullptr;
	run(3.0);
	EXPECT_LT(distance(mine, truth), 0.011);

	// A blow on the host arrives as a correction.
	component<RigidBodyComponent>(truth)->applyImpulse(Vector3(1000.0f, 0.0f, 0.0f));
	const double before = truth->getWorldPosition().x;
	run(3.0);
	EXPECT_GT(truth->getWorldPosition().x, before + 0.5);
	EXPECT_LT(distance(mine, truth), 0.011);
}

TEST_F(NetVehicle, ASilentDriverBrakes) {
	start("car", kBadLink);
	keyboard = [] { return DriveInput{1.0f, 0.0f, 0.0f}; };
	run(2.0);
	machines[1]->socket.setConditions({0.1, 0.0, 1.0, 0.0});
	run(4.0);
	EXPECT_NEAR(component<VehicleComponent>(truth)->getForwardSpeed(), 0.0f, 0.05f);
}

TEST_F(NetVehicle, ASlowLinkKeepsTheFrameRate) {
	start("car", {0.4, 0.02, 0.05, 0.0});
	keyboard = [] { return DriveInput{0.6f, 0.4f, 0.0f}; };
	run(1.0);
	const uint64_t before = player().correctionCount();
	run(4.0, [&] {
		// Every result differs from the prediction.
		component<RigidBodyComponent>(truth)->applyImpulse(Vector3(300.0f, 0.0f, 0.0f));
	});
	const uint64_t corrections = player().correctionCount() - before;
	EXPECT_GT(corrections, 10u);
	// About 50 steps are under way, of which 8 may be repeated in each step.
	EXPECT_LT(corrections, 60u);
}

TEST_F(NetVehicle, NothingVanishesDuringARepetition) {
	start("sled", kBadLink);
	int refused = 0;
	duringStep = [&](WorldObject* object, bool replaying) {
		if (!replaying) return;
		EXPECT_THROW(object->getParent()->removeChild(object), std::logic_error);
		EXPECT_THROW(object->removeComponent(component<RigidBodyComponent>(object)),
				std::logic_error);
		refused++;
	};
	component<RigidBodyComponent>(truth)->applyImpulse(Vector3(900.0f, 0.0f, 0.0f));
	run(1.0);
	duringStep = nullptr;
	EXPECT_GT(refused, 0);
	EXPECT_TRUE(machines[1]->system.session().active());
	EXPECT_NE(copyOn(1), nullptr);
}

TEST(PredictedState, RejectsWhatNoHostSends) {
	BodyState body;
	body.position = WorldVector3(1.0, 2.0, 3.0);
	body.drive.emplace();
	body.drive->gear = -1;
	body.drive->wheelSpeeds = {1.0f, 2.0f};
	const auto encode = [](const PredictedState& state) {
		std::vector<uint8_t> bytes(1024);
		BitWriter writer(bytes.data(), bytes.size());
		writeState(writer, state);
		bytes.resize(writer.byteCount());
		return bytes;
	};
	const std::vector<uint8_t> valid = encode(body);
	PredictedState read;
	{
		BitReader reader(valid.data(), valid.size());
		ASSERT_TRUE(readState(reader, read));
		const auto& copy = std::get<BodyState>(read);
		EXPECT_EQ(copy.position, body.position);
		EXPECT_EQ(copy.drive->gear, -1);
		EXPECT_EQ(copy.drive->wheelSpeeds, body.drive->wheelSpeeds);
		EXPECT_TRUE(copy.memory.empty());
	}
	for (size_t size = 0; size < valid.size(); size++) {
		BitReader reader(valid.data(), size);
		EXPECT_FALSE(readState(reader, read)) << size;
	}
	const auto rejects = [&](const BodyState& state) {
		const std::vector<uint8_t> bytes = encode(state);
		BitReader reader(bytes.data(), bytes.size());
		return !readState(reader, read);
	};
	BodyState bad = body;
	bad.drive->wheelSpeeds[1] = std::nanf("");
	EXPECT_TRUE(rejects(bad));
	bad = body;
	bad.linearVelocity.y = std::nanf("");
	EXPECT_TRUE(rejects(bad));
	// Finite, yet beyond what the physics simulation can compute with.
	bad = body;
	bad.position.x = 1.0e30;
	EXPECT_TRUE(rejects(bad));
	bad = body;
	bad.drive->engineRpm = 1.0e30f;
	EXPECT_TRUE(rejects(bad));
	bad = body;
	bad.linearVelocity.y = 1.0e30f;
	EXPECT_FALSE(rejects(bad)) << "a host sends the greatest permitted speed";
	EXPECT_LT(std::get<BodyState>(read).linearVelocity.y, 1.0e6f);
	bad = body;
	bad.rotation = Quaternion(0.0f, 0.0f, 0.0f, 0.0f);
	EXPECT_TRUE(rejects(bad));
	bad = body;
	bad.drive->wheelSpeeds.assign(VehicleComponent::kMaxWheels + 1, 0.0f);
	EXPECT_TRUE(rejects(bad));
	const uint8_t unknownKind = 3;
	BitReader reader(&unknownKind, 1);
	EXPECT_FALSE(readState(reader, read));
}
