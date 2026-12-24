#ifndef BIRD_TESTS_NETWORKTESTGAME_H
#define BIRD_TESTS_NETWORKTESTGAME_H

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "animation/skeletal/SkeletalAnimationComponent.h"
#include "animation/skeletal/SkeletalAsset.h"
#include "animation/skeletal/SkeletalClip.h"
#include "animation/skeletal/Skeleton.h"
#include "events/EventBus.h"
#include "network/NetworkSystem.h"
#include "network/replication/NetworkAnimationComponent.h"
#include "network/replication/NetworkInputComponent.h"
#include "network/rpc/RemoteCalls.h"
#include "network/socket/MemoryHub.h"
#include "network/socket/NetSimulator.h"
#include "network/wire/Quantize.h"
#include "physics/PhysicsServer.h"
#include "physics/RigidBodyComponent.h"
#include "scene/Scene.h"
#include "serialization/BuiltinComponents.h"
#include "serialization/ComponentRegistry.h"
#include "serialization/PrefabManager.h"

/** A small game that uses every part of the network system at once. */
namespace bird::testgame {

constexpr double kFrame = 1.0 / 60.0;

/** Set BIRD_LONG_TESTS=1 for runs of many minutes, as before a release. */
inline bool longRun() {
	const char* wanted = std::getenv("BIRD_LONG_TESTS");
	return wanted != nullptr && *wanted == '1';
}

/** BIRD_TEST_SEED, which gives a long run another course, or `usual`. */
inline uint32_t seedOr(uint32_t usual) {
	const char* wanted = std::getenv("BIRD_TEST_SEED");
	return wanted != nullptr ? static_cast<uint32_t>(std::strtoul(wanted, nullptr, 10)) : usual;
}

struct Push {
	float x = 0.0f;
	float z = 0.0f;

	void write(BitWriter& writer) const {
		range().write(writer, x);
		range().write(writer, z);
	}
	bool read(BitReader& reader) {
		return range().read(reader, x) && range().read(reader, z);
	}
	static const QuantizedRange& range() {
		static const QuantizedRange value(-1.0f, 1.0f, 0.01f);
		return value;
	}
};

template <typename T>
T* componentOf(WorldObject& object) {
	for (const auto& candidate : object.getComponents()) {
		if (auto* found = dynamic_cast<T*>(candidate.get())) return found;
	}
	return nullptr;
}

/** While set, no player pushes, so that every object comes to rest. */
inline bool resting = false;

/** Pushes a body about in circles. */
class PushInput : public PlayerInputComponent<Push> {
   protected:
	Push sampleInput() override {
		if (resting) return {};
		m_seconds += static_cast<float>(kFrame);
		return {std::cos(m_seconds), std::sin(m_seconds)};
	}
	void simulate(const Push& push, float) override {
		if (push.x == 0.0f && push.z == 0.0f) return;
		// The pull toward the centre keeps long runs on the floor.
		const Vector3 place(world_object()->getWorldPosition());
		componentOf<RigidBodyComponent>(*world_object())
				->applyForce(Vector3(push.x, 0.0f, push.z) * 1500.0f -
							 Vector3(place.x, 0.0f, place.z) * 15.0f);
	}

   private:
	float m_seconds = 0.0f;
};

inline std::shared_ptr<const SkeletalAsset> makeAsset() {
	auto asset = std::make_shared<SkeletalAsset>();
	asset->skeleton = std::make_shared<Skeleton>();
	asset->skeleton->addJoint("root", -1, Matrix4(1.0f), JointTransform{});
	asset->clips.push_back(std::make_shared<SkeletalClip>("Run", 1.5f));
	asset->clips.push_back(std::make_shared<SkeletalClip>("Idle", 2.0f));
	return asset;
}

/** One computer in the game. */
struct Machine {
	Machine(MemoryHub& hub, const NetConditions& conditions, uint32_t seed)
		: plug(hub.open()), socket(*plug, conditions, seed), system(events, socket) {
		scene.init(nullptr);
		system.setScene(&scene);
		for (const char* name : {"meadow", "cave"}) {
			system.levels().registerLevel(name, [](Scene& level) {
				RigidBodySettings still;
				still.motionType = MotionType::Static;
				auto floor = _own_mk<WorldObject>();
				floor->addComponent(_own_mk<RigidBodyComponent>(
						CollisionShape::box(Vector3(200.0f, 1.0f, 200.0f)), still));
				floor->setWorldPosition(WorldVector3(0.0, -1.0, 0.0));
				level.addChild(std::move(floor));
			});
		}
		CallOptions options;
		options.target = CallTarget::Everyone;
		options.openToEveryone = true;
		system.calls().declare<Push>(
				"wave", options, [this](const RemoteCall&, const Push&) { waves++; });
		events.subscribe("net.player_ready", [this](const EventPayload& payload) {
			const auto id = static_cast<uint32_t>(payload.getInt("peerId"));
			system.replication().spawn(
					"hero", WorldVector3(id % 8 * 3.0, 0.6, id / 8 % 8 * 3.0), {1, 0, 0, 0}, id);
		});
		for (const char* name : {"net.failed", "net.disconnected"}) {
			events.subscribe(name,
					[this](const EventPayload& payload) { ending = payload.getString("reason"); });
		}
	}
	NetSession& session() {
		return system.session();
	}
	/** Gives new heroes a skeleton, as a script does after the spawn, and animates them. */
	void animate(const std::shared_ptr<const SkeletalAsset>& asset) {
		for (const auto& child : scene.getChildren()) {
			auto* shared = componentOf<NetworkAnimationComponent>(*child);
			if (shared == nullptr) continue;
			auto* animation = componentOf<SkeletalAnimationComponent>(*child);
			if (animation == nullptr) {
				auto made = _own_mk<SkeletalAnimationComponent>(asset);
				animation = made.get();
				child->addComponent(std::move(made));
				animation->play("Idle");
			}
			shared->process(static_cast<float>(kFrame));
			animation->process(static_cast<float>(kFrame));
		}
	}

	EventBus events;
	std::unique_ptr<NetSocket> plug;
	NetSimulator socket;
	Scene scene;
	NetworkSystem system;
	std::string ending;
	int waves = 0;
	/** Off, as after a crash. */
	bool running = true;
};

class Game : public ::testing::Test {
   protected:
	void SetUp() override {
		registerBuiltinComponents();
		auto& registry = ComponentRegistry::instance();
		if (!registry.isRegistered("PushInput")) {
			registry.registerComponent<PushInput>(
					"PushInput", [](ComponentMetaBuilder<PushInput>&) {});
		}
		PrefabManager::get()->clear();
		resting = false;
		WorldObject hero;
		RigidBodySettings body;
		body.motionType = MotionType::Dynamic;
		body.mass = 200.0f;
		hero.addComponent(_own_mk<RigidBodyComponent>(CollisionShape::box(Vector3(0.5f)), body));
		hero.addComponent(_own_mk<PushInput>());
		auto shared = _own_mk<NetworkAnimationComponent>();
		shared->shareFloat("speed");
		shared->shareInt("weapon");
		shared->shareTrigger("jump");
		hero.addComponent(std::move(shared));
		ASSERT_TRUE(PrefabManager::get()->registerPrefabFromEntity("hero", &hero));
	}
	void TearDown() override {
		machines.clear();
		PrefabManager::get()->clear();
	}

	Machine& add(const NetConditions& conditions = {}) {
		machines.push_back(std::make_unique<Machine>(hub, conditions, ++m_seed));
		return *machines.back();
	}
	static JoinSettings requestTo(const NetEndpoint& address) {
		const std::string text = address.toString();
		JoinSettings request;
		request.host = text.substr(1, text.find(']') - 1);
		request.port = address.port;
		return request;
	}
	/** One frame of every machine; `between` runs while messages are in transit. */
	void frame(const std::function<void()>& between = [] {}) {
		for (auto& machine : machines) {
			if (!machine->running) continue;
			machine->socket.update(now);
			machine->system.receive(now);
			machine->system.replication().beforeStep(static_cast<float>(kFrame));
		}
		physics.step(static_cast<float>(kFrame));
		for (auto& machine : machines) {
			if (!machine->running) continue;
			machine->system.replication().afterStep();
			machine->events.dispatchQueued();
			machine->animate(asset);
			machine->system.transmit(now, now);
		}
		between();
		now += kFrame;
	}
	void run(double seconds) {
		for (const double end = now + seconds; now < end;) frame();
	}

	std::shared_ptr<const SkeletalAsset> asset = makeAsset();
	PhysicsServer physics{PhysicsServerSettings{8 * 1024 * 1024, 2}};
	MemoryHub hub;
	std::vector<std::unique_ptr<Machine>> machines;
	double now = 1000.0;

   private:
	uint32_t m_seed = 0;
};

}  // namespace bird::testgame

#endif	// BIRD_TESTS_NETWORKTESTGAME_H
