#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "physics/PhysicsReplay.h"
#include "physics/PhysicsServer.h"
#include "physics/PhysicsWorld.h"
#include "physics/RigidBodyComponent.h"
#include "physics/VehicleComponent.h"
#include "scene/Scene.h"
#include "serialization/BuiltinComponents.h"
#include "serialization/PrefabManager.h"

using namespace bird;

namespace {

constexpr float kStep = 1.0f / 60.0f;

class VehicleTest : public ::testing::Test {
   protected:
	struct Car {
		WorldObject* object = nullptr;
		RigidBodyComponent* body = nullptr;
		VehicleComponent* vehicle = nullptr;
	};

	void SetUp() override {
		addBox(Vector3(300.0f, 1.0f, 300.0f), WorldVector3(0.0, -1.0, 0.0), MotionType::Static);
	}

	RigidBodyComponent* addBox(
			const Vector3& halfExtents, const WorldVector3& position, MotionType type) {
		auto object = _own_mk<WorldObject>();
		RigidBodySettings settings;
		settings.motionType = type;
		settings.friction = 1.0f;
		auto body = _own_mk<RigidBodyComponent>(CollisionShape::box(halfExtents), settings);
		RigidBodyComponent* raw = body.get();
		object->addComponent(std::move(body));
		object->setWorldPosition(position);
		root->addChild(std::move(object));
		return raw;
	}

	static void addWheels(VehicleComponent& vehicle) {
		for (const float z : {-1.4f, 1.4f}) {
			for (const float x : {-0.9f, 0.9f}) {
				VehicleWheel wheel;
				wheel.position = Vector3(x, -0.4f, z);
				wheel.driven = z > 0.0f;
				wheel.maxSteerDegrees = z < 0.0f ? 35.0f : 0.0f;
				wheel.handBrakeTorque = z > 0.0f ? 4000.0f : 0.0f;
				vehicle.addWheel(wheel);
			}
		}
	}

	Car addCar(const WorldVector3& position, MotionType type = MotionType::Dynamic) {
		auto object = _own_mk<WorldObject>();
		RigidBodySettings settings;
		settings.mass = 1200.0f;
		settings.motionType = type;
		auto vehicle = _own_mk<VehicleComponent>();
		addWheels(*vehicle);
		Car car;
		car.object = object.get();
		car.vehicle = vehicle.get();
		// Before its body: the order must not matter.
		object->addComponent(std::move(vehicle));
		auto body = _own_mk<RigidBodyComponent>(
				CollisionShape::box(Vector3(0.9f, 0.3f, 2.0f)), settings);
		car.body = body.get();
		object->addComponent(std::move(body));
		object->setWorldPosition(position);
		root->addChild(std::move(object));
		return car;
	}

	void run(double seconds) {
		for (int step = 0; step < std::lround(seconds / kStep); step++) server.step(kStep);
	}

	PhysicsServer server{PhysicsServerSettings{8 * 1024 * 1024, 2}};
	_own<Scene> root = _own_mk<Scene>();
};

}  // namespace

TEST_F(VehicleTest, DrivesSteersBrakesAndReverses) {
	const Car car = addCar(WorldVector3(0.0, 0.9, 0.0));
	run(1.0);
	for (int wheel = 0; wheel < car.vehicle->getWheelCount(); wheel++) {
		EXPECT_TRUE(car.vehicle->isWheelOnGround(wheel));
		EXPECT_NEAR(car.vehicle->getWheelWorldPosition(wheel).y, 0.35, 0.03);
	}
	EXPECT_NEAR(car.vehicle->getForwardSpeed(), 0.0f, 0.05f);

	car.vehicle->setControls(1.0f, 0.0f);
	run(4.0);
	EXPECT_LT(car.object->getWorldPosition().z, -15.0) << "the front is -Z";
	EXPECT_NEAR(car.object->getWorldPosition().x, 0.0, 0.5);
	EXPECT_GT(car.vehicle->getForwardSpeed(), 8.0f);
	EXPECT_GE(car.vehicle->getGear(), 1);
	EXPECT_GT(car.vehicle->getEngineRpm(), 1000.0f);

	car.vehicle->setControls(0.3f, 0.5f);
	const double before = car.object->getWorldPosition().x;
	run(1.0);
	EXPECT_GT(car.object->getWorldPosition().x, before + 0.5) << "positive steers right";

	// Backwards while rolling ahead: brakes, then reverses.
	car.vehicle->setControls(-1.0f, 0.0f);
	const float speed = car.vehicle->getForwardSpeed();
	run(1.0);
	EXPECT_LT(car.vehicle->getForwardSpeed(), speed - 3.0f);
	run(5.0);
	EXPECT_LT(car.vehicle->getForwardSpeed(), -1.0f);

	car.vehicle->setControls(0.0f, 0.0f, 1.0f);
	run(6.0);
	EXPECT_NEAR(car.vehicle->getForwardSpeed(), 0.0f, 0.05f);
	EXPECT_TRUE(car.body->isSleeping());
	car.vehicle->setControls(1.0f, 0.0f);
	run(1.0);
	EXPECT_GT(car.vehicle->getForwardSpeed(), 0.5f) << "the throttle wakes it";
}

TEST_F(VehicleTest, RejectsWhatCannotDrive) {
	VehicleSettings settings;
	settings.maxRpm = 10.0f;
	EXPECT_THROW(VehicleComponent{settings}, std::invalid_argument);
	VehicleComponent vehicle;
	VehicleWheel wheel;
	wheel.radius = 0.0f;
	EXPECT_THROW(vehicle.addWheel(wheel), std::invalid_argument);
	wheel = {};
	wheel.position.x = std::numeric_limits<float>::quiet_NaN();
	EXPECT_THROW(vehicle.addWheel(wheel), std::invalid_argument);
	EXPECT_THROW(vehicle.getWheel(0), std::out_of_range);
	EXPECT_THROW(vehicle.setControls(std::numeric_limits<float>::infinity(), 0.0f),
			std::invalid_argument);
	for (size_t index = 0; index < VehicleComponent::kMaxWheels; index++) vehicle.addWheel({});
	EXPECT_THROW(vehicle.addWheel({}), std::length_error);

	const Car car = addCar(WorldVector3(0.0, 0.9, 0.0));
	EXPECT_THROW(car.vehicle->addWheel({}), std::logic_error);
}

TEST_F(VehicleTest, LeavesTheWorldInAnyOrder) {
	const Car first = addCar(WorldVector3(0.0, 0.9, 0.0));
	const Car second = addCar(WorldVector3(10.0, 0.9, 0.0));
	const Car third = addCar(WorldVector3(20.0, 0.9, 0.0));
	run(0.5);
	first.object->removeComponent(first.body);
	run(0.1);
	EXPECT_EQ(first.vehicle->getGear(), 0);
	EXPECT_FALSE(first.vehicle->isWheelOnGround(0));
	second.object->removeComponent(second.vehicle);
	run(0.1);
	root->removeChild(third.object);
	run(0.1);
	addCar(WorldVector3(30.0, 0.9, 0.0));  // destroyed with the scene
}

TEST_F(VehicleTest, TurnsTheWheelsOfAVehicleMovedByAnother) {
	const Car car = addCar(WorldVector3(0.0, 0.75, 0.0), MotionType::Kinematic);
	car.vehicle->_setShownSteering(1.0f);
	run(0.1);
	car.object->setWorldPosition(WorldVector3(0.0, 0.75, -0.35));
	run(kStep);
	// One radian: the top of the wheel moves ahead.
	const Vector3 top = car.vehicle->getWheelRotation(2) * Vector3(0.0f, 1.0f, 0.0f);
	EXPECT_NEAR(top.z, -std::sin(1.0f), 0.01f);
	const Vector3 front = car.vehicle->getWheelRotation(0) * Vector3(1.0f, 0.0f, 0.0f);
	EXPECT_GT(front.z, 0.5f) << "steered to the right, the right end of the axle points back";
	EXPECT_FALSE(car.vehicle->isWheelOnGround(0));
	EXPECT_EQ(car.vehicle->getEngineRpm(), 0.0f);
}

TEST_F(VehicleTest, SurvivesAPrefab) {
	registerBuiltinComponents();
	PrefabManager::get()->clear();
	WorldObject original;
	RigidBodySettings body;
	body.mass = 900.0f;
	original.addComponent(_own_mk<RigidBodyComponent>(CollisionShape::box(Vector3(1.0f)), body));
	VehicleSettings settings;
	settings.engineTorque = 321.0f;
	auto vehicle = _own_mk<VehicleComponent>(settings);
	addWheels(*vehicle);
	original.addComponent(std::move(vehicle));
	PrefabManager::get()->registerPrefabFromEntity("car", &original);
	const auto copy = PrefabManager::get()->instantiatePrefabDetached("car");
	PrefabManager::get()->clear();
	const VehicleComponent* restored = nullptr;
	for (const auto& component : copy->getComponents()) {
		if (const auto* found = dynamic_cast<const VehicleComponent*>(component.get())) {
			restored = found;
		}
	}
	ASSERT_NE(restored, nullptr);
	EXPECT_EQ(restored->getSettings().engineTorque, 321.0f);
	ASSERT_EQ(restored->getWheelCount(), 4);
	EXPECT_EQ(restored->getWheel(2).position, Vector3(-0.9f, -0.4f, 1.4f));
	EXPECT_TRUE(restored->getWheel(2).driven);
	EXPECT_EQ(restored->getWheel(0).maxSteerDegrees, 35.0f);
}

TEST_F(VehicleTest, ARepeatedDriveFollowsTheSamePath) {
	const Car car = addCar(WorldVector3(0.0, 0.9, 0.0));
	run(1.0);
	const auto drive = [&](int step) {
		car.vehicle->setControls(1.0f, std::sin(static_cast<float>(step) * 0.05f));
	};
	for (int step = 0; step < 60; step++) {
		drive(step);
		server.step(kStep);
	}
	const BodyState start = car.body->_saveState();
	ASSERT_TRUE(start.drive.has_value());
	std::vector<WorldVector3> path;
	for (int step = 60; step < 150; step++) {
		drive(step);
		server.step(kStep);
		path.push_back(car.object->getWorldPosition());
	}
	car.body->_restoreState(start, start.memory);
	{
		PhysicsReplay replay(*car.body, 30.0f);
		for (int step = 60; step < 150; step++) {
			drive(step);
			replay.step(kStep);
			ASSERT_LT(glm::length(car.object->getWorldPosition() - path[step - 60]), 1.0e-3)
					<< step;
		}
	}

	// Without the solver's memory, as with a state from another machine. Spinning
	// wheels magnify the smallest difference, hence only a third of a second.
	car.body->_restoreState(start, {});
	PhysicsReplay replay(*car.body, 30.0f);
	for (int step = 60; step < 80; step++) {
		drive(step);
		replay.step(kStep);
	}
	EXPECT_LT(glm::length(car.object->getWorldPosition() - path[19]), 0.15);
}

TEST_F(VehicleTest, AReplayLeavesEverythingElseAlone) {
	const Car car = addCar(WorldVector3(0.0, 0.9, 0.0));
	const Car other = addCar(WorldVector3(8.0, 0.9, 0.0));
	// In the path of the car: a sleeping crate. Elsewhere: a falling one, and a stack.
	RigidBodyComponent* wall =
			addBox(Vector3(0.5f), WorldVector3(0.0, 0.5, -8.0), MotionType::Dynamic);
	wall->setFriction(0.0f);
	int begins = 0;
	int ends = 0;
	std::vector<RigidBodyComponent*> stack;
	for (int level = 0; level < 4; level++) {
		stack.push_back(addBox(
				Vector3(0.5f), WorldVector3(20.0, 0.5 + level * 1.01, 0.0), MotionType::Dynamic));
		stack.back()->setOnContactBegin([&](const ContactEvent&) { begins++; });
		stack.back()->setOnContactEnd([&](const ContactEvent&) { ends++; });
	}
	run(3.0);
	ASSERT_TRUE(wall->isSleeping());
	RigidBodyComponent* falling =
			addBox(Vector3(0.5f), WorldVector3(-20.0, 50.0, 0.0), MotionType::Dynamic);
	other.vehicle->setControls(1.0f, 0.0f);
	stack[3]->applyImpulse(Vector3(500.0f, 0.0f, 0.0f));  // awake, still in contact
	run(0.2);
	const BodyState start = car.body->_saveState();
	const int beginsBefore = begins;
	const int endsBefore = ends;
	const Vector3 speed = falling->getLinearVelocity();
	const WorldVector3 height = falling->world_object()->getWorldPosition();
	const BodyState otherBefore = other.body->_saveState();
	const WorldVector3 wallBefore = wall->world_object()->getWorldPosition();

	car.body->_restoreState(start, start.memory);
	car.vehicle->setControls(1.0f, 0.0f);
	{
		PhysicsReplay replay(*car.body, 20.0f);
		for (int step = 0; step < 240; step++) replay.step(kStep);
		EXPECT_GT(car.object->getWorldPosition().z, -5.6) << "the crate stood like a wall";
	}
	EXPECT_LT(car.object->getWorldPosition().z, -4.0);
	EXPECT_EQ(begins, beginsBefore);
	EXPECT_EQ(ends, endsBefore);
	EXPECT_TRUE(wall->isSleeping());
	EXPECT_EQ(wall->world_object()->getWorldPosition(), wallBefore);
	EXPECT_EQ(falling->getLinearVelocity(), speed);
	EXPECT_EQ(falling->world_object()->getWorldPosition(), height);
	EXPECT_FALSE(falling->isSleeping());
	const BodyState otherAfter = other.body->_saveState();
	EXPECT_EQ(otherAfter.memory, otherBefore.memory);

	// The world goes on: the crate moves now, the other car drives, contacts settle.
	run(1.0);
	EXPECT_LT(falling->getLinearVelocity().y, speed.y - 5.0f);
	EXPECT_GT(other.vehicle->getForwardSpeed(), 1.0f);
	EXPECT_LT(wall->world_object()->getWorldPosition().z, wallBefore.z - 0.01);
	run(4.0);
	EXPECT_GE(begins, ends) << "no contact ended twice";
	EXPECT_TRUE(stack[0]->isSleeping());
}

TEST_F(VehicleTest, TenRepeatedStepsAreCheap) {
	const Car car = addCar(WorldVector3(0.0, 0.9, 0.0));
	for (int index = 0; index < 200; index++) {
		addBox(Vector3(0.4f), WorldVector3(10.0 + index % 20, 0.5, 5.0 + index / 20),
				MotionType::Dynamic);
	}
	car.vehicle->setControls(1.0f, 0.2f);
	run(0.5);
	const BodyState start = car.body->_saveState();
	double best = 1.0e9;
	for (int attempt = 0; attempt < 20; attempt++) {
		const auto begin = std::chrono::steady_clock::now();
		car.body->_restoreState(start, start.memory);
		{
			PhysicsReplay replay(*car.body, 5.0f);
			for (int step = 0; step < 10; step++) replay.step(kStep);
		}
		const std::chrono::duration<double, std::milli> taken =
				std::chrono::steady_clock::now() - begin;
		best = std::min(best, taken.count());
	}
	RecordProperty("milliseconds", std::to_string(best));
	std::printf("ten repeated steps: %.3f ms\n", best);
	EXPECT_LT(best, 2.0);
}
