#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "animation/skeletal/SkeletalAnimationComponent.h"
#include "animation/skeletal/SkeletalAsset.h"
#include "animation/skeletal/SkeletalClip.h"
#include "animation/skeletal/Skeleton.h"
#include "events/EventBus.h"
#include "network/NetworkSystem.h"
#include "network/replication/NetworkAnimationComponent.h"
#include "network/replication/NetworkIdentityComponent.h"
#include "network/socket/MemoryHub.h"
#include "network/socket/NetSimulator.h"
#include "scene/Scene.h"
#include "serialization/BuiltinComponents.h"
#include "serialization/PrefabManager.h"

using namespace bird;

namespace {

constexpr double kFrame = 1.0 / 60.0;
constexpr NetConditions kBadLink{0.05, 0.02, 0.05, 0.02};

/** A skeleton of one joint with clips "Attack" (0.5 s), "Run" (1.5 s), and "Idle" (2 s). */
std::shared_ptr<const SkeletalAsset> makeAsset() {
	auto asset = std::make_shared<SkeletalAsset>();
	asset->skeleton = std::make_shared<Skeleton>();
	asset->skeleton->addJoint("root", -1, Matrix4(1.0f), JointTransform{});
	asset->clips.push_back(std::make_shared<SkeletalClip>("Run", 1.5f));
	asset->clips.push_back(std::make_shared<SkeletalClip>("Idle", 2.0f));
	asset->clips.push_back(std::make_shared<SkeletalClip>("Attack", 0.5f));
	return asset;
}

template <typename T>
T* findIn(WorldObject& object) {
	for (const auto& component : object.getComponents()) {
		if (auto* found = dynamic_cast<T*>(component.get())) return found;
	}
	return nullptr;
}

struct Machine {
	Machine(MemoryHub& hub, const NetConditions& conditions, uint32_t seed)
		: plug(hub.open()), socket(*plug, conditions, seed), system(events, socket) {
		scene.init(nullptr);
		system.setScene(&scene);
	}

	WorldObject* actor() {
		return system.replication().find(1);
	}
	SkeletalAnimationComponent& animation() {
		return *findIn<SkeletalAnimationComponent>(*actor());
	}

	EventBus events;
	std::unique_ptr<NetSocket> plug;
	NetSimulator socket;
	Scene scene;
	NetworkSystem system;
	/** The game script of this machine. */
	std::function<void()> script;
	/** How often the trigger "jump" fired here. */
	int jumps = 0;
	/** Phase of the clip after each frame, by server time. */
	std::map<double, float> phases;
};

class NetAnimation : public ::testing::Test {
   protected:
	void SetUp() override {
		registerBuiltinComponents();
		PrefabManager::get()->clear();
	}
	void TearDown() override {
		machines.clear();
		PrefabManager::get()->clear();
	}

	void registerActor(bool ownerDrives = false) {
		WorldObject actor;
		auto shared = _own_mk<NetworkAnimationComponent>();
		shared->shareFloat("speed");
		shared->shareBool("armed");
		shared->shareInt("weapon");
		shared->shareTrigger("jump");
		shared->shareLayerWeight("aim");
		shared->setOwnerDrives(ownerDrives);
		actor.addComponent(std::move(shared));
		ASSERT_TRUE(PrefabManager::get()->registerPrefabFromEntity("actor", &actor));
	}
	Machine& add(const NetConditions& conditions = {}) {
		machines.push_back(std::make_unique<Machine>(
				hub, conditions, static_cast<uint32_t>(machines.size() + 1)));
		return *machines.back();
	}
	Machine& join() {
		Machine& client = add(kBadLink);
		const NetEndpoint address = machines.front()->socket.localEndpoint();
		const std::string text = address.toString();
		JoinSettings request;
		request.host = text.substr(1, text.find(']') - 1);
		request.port = address.port;
		client.system.session().join(request);
		return client;
	}
	Machine& host() {
		Machine& machine = add(kBadLink);
		machine.system.session().host(ServerSettings{});
		return machine;
	}
	void run(double seconds) {
		for (const double end = now + seconds; now < end; now += kFrame) {
			for (auto& machine : machines) frame(*machine);
		}
	}
	void frame(Machine& machine) {
		machine.socket.update(now);
		machine.system.receive(now);
		machine.events.dispatchQueued();
		if (WorldObject* actor = machine.actor()) {
			auto* animation = findIn<SkeletalAnimationComponent>(*actor);
			if (animation == nullptr) {
				// As a script does in init(), after the spawn.
				auto made = _own_mk<SkeletalAnimationComponent>(asset);
				animation = made.get();
				actor->addComponent(std::move(made));
				AnimationLayer aim;
				aim.name = "aim";
				aim.weight = 0.0f;
				animation->addLayer(std::move(aim));
			}
			if (machine.script) machine.script();
			findIn<NetworkAnimationComponent>(*actor)->process(static_cast<float>(kFrame));
			if (animation->getAnimator().getParameters().consumeTrigger("jump")) machine.jumps++;
			animation->process(static_cast<float>(kFrame));
			if (const PlaybackClock* clock = animation->getAnimator().getClock()) {
				const auto seconds = NetworkIdentityComponent::find(*actor)->_shownSeconds();
				if (seconds) machine.phases[*seconds] = clock->getPhase();
			}
		}
		machine.system.transmit(now, now);
	}
	/** Seconds between the clip on a client and the host's at the moment on display. */
	static double mismatch(Machine& host, Machine& client, double period) {
		const auto shown = std::prev(client.phases.end());
		const auto truth = host.phases.lower_bound(shown->first);
		if (truth == host.phases.end()) return period;
		return std::fabs(std::remainder(double(truth->second) - shown->second, period));
	}

	std::shared_ptr<const SkeletalAsset> asset = makeAsset();
	MemoryHub hub;
	std::vector<std::unique_ptr<Machine>> machines;
	double now = 1000.0;
};

constexpr double kTick = 1.0 / 30.0;

}  // namespace

TEST_F(NetAnimation, ALateArrivalSeesTheSameMoment) {
	registerActor();
	Machine& server = host();
	Machine& early = join();
	run(1.0);
	server.system.replication().spawn("actor", {}, {1, 0, 0, 0});
	run(0.5);
	server.animation().play("Run");
	server.animation().setSpeed(1.3f);
	run(7.7);
	Machine& late = join();
	run(1.0);
	ASSERT_NE(late.actor(), nullptr);
	for (Machine* client : {&early, &late}) {
		EXPECT_EQ(client->animation().getCurrentClipName(), "Run");
		EXPECT_LT(mismatch(server, *client, 1.5), kTick);
	}

	// Pausing, slowing, and a ping-pong clip arrive as well.
	server.animation().crossFade("Idle", 0.3f, LoopMode::PingPong);
	run(9.0);
	for (Machine* client : {&early, &late}) {
		EXPECT_EQ(client->animation().getCurrentClipName(), "Idle");
		EXPECT_LT(mismatch(server, *client, 4.0), kTick);
	}
	server.animation().pause();
	run(1.0);
	const float still = server.animation().getAnimator().getClock()->getPhase();
	for (Machine* client : {&early, &late}) {
		EXPECT_NEAR(client->animation().getAnimator().getClock()->getPhase(), still, 0.02f);
	}
	server.animation().stop();
	run(0.5);
	EXPECT_FALSE(early.animation().isPlaying());
}

TEST_F(NetAnimation, AClipThatRepeatsStartsAgain) {
	registerActor();
	Machine& server = host();
	Machine& client = join();
	run(1.0);
	server.system.replication().spawn("actor", {}, {1, 0, 0, 0});
	run(0.5);
	int finished = 0;
	client.animation().setOnFinished([&finished] { finished++; });
	for (int i = 0; i < 4; i++) {
		server.animation().play("Attack", LoopMode::Once);
		run(1.0);
	}
	EXPECT_EQ(finished, 4);
}

TEST_F(NetAnimation, ParametersTriggersAndLayersArrive) {
	registerActor();
	Machine& server = host();
	Machine& client = join();
	run(1.0);
	server.system.replication().spawn("actor", {}, {1, 0, 0, 0});
	run(0.5);
	server.animation().setFloat("speed", 4.25f);
	server.animation().setBool("armed", true);
	server.animation().setInt("weapon", -7);
	server.animation().setLayerWeight("aim", 0.75f);
	server.animation().setTrigger("jump");
	run(1.0);
	// Twice between two transmissions, and then on every frame for a while.
	for (int i = 0; i < 2; i++) {
		server.animation().setTrigger("jump");
		run(kFrame);
	}
	run(1.0);
	EXPECT_EQ(server.jumps, 3);
	int frames = 0;
	server.script = [&] {
		if (frames++ < 20) server.animation().setTrigger("jump");
	};
	run(2.0);
	EXPECT_EQ(server.jumps, 23);
	EXPECT_EQ(client.jumps, server.jumps);
	EXPECT_FLOAT_EQ(client.animation().getFloat("speed"), 4.25f);
	EXPECT_TRUE(client.animation().getBool("armed"));
	EXPECT_EQ(client.animation().getInt("weapon"), -7);
	EXPECT_FLOAT_EQ(client.animation().getAnimator().getLayers().at(0).weight, 0.75f);

	// What fired in the past does not fire again for a late arrival.
	Machine& late = join();
	run(1.0);
	EXPECT_FLOAT_EQ(late.animation().getFloat("speed"), 4.25f);
	EXPECT_EQ(late.jumps, 0);
}

TEST_F(NetAnimation, TheOwnerMayDriveItsOwnCharacter) {
	registerActor(true);
	Machine& server = host();
	Machine& owner = join();
	Machine& other = join();
	run(1.0);
	server.system.replication().spawn(
			"actor", {}, {1, 0, 0, 0}, owner.system.session().localPeerId());
	run(0.5);
	server.animation().play("Idle");
	server.animation().setFloat("speed", 1.0f);
	owner.animation().play("Run");
	owner.animation().setFloat("speed", 2.0f);
	run(1.0);
	EXPECT_EQ(owner.animation().getCurrentClipName(), "Run");
	EXPECT_FLOAT_EQ(owner.animation().getFloat("speed"), 2.0f);
	EXPECT_EQ(other.animation().getCurrentClipName(), "Idle");
	EXPECT_FLOAT_EQ(other.animation().getFloat("speed"), 1.0f);
}

TEST_F(NetAnimation, RefusesWhatNoHostCanHaveSent) {
	WorldObject actor;
	actor.addComponent(_own_mk<SkeletalAnimationComponent>(asset));
	auto made = _own_mk<NetworkAnimationComponent>();
	NetworkAnimationComponent& shared = *made;
	shared.shareFloat("speed");
	actor.addComponent(std::move(made));
	const NetFieldCodec& playback = *shared._replicatedFields().at(0).codec;
	const NetFieldCodec& speed = *shared._replicatedFields().at(1).codec;

	uint32_t one = 0;
	net::packFloat(1.0f, one);
	const std::vector<uint32_t> valid = {3, 0, 1, one, 0, 0, 0, 0};
	EXPECT_TRUE(playback.apply(shared, valid.data()));
	const uint32_t nan = 0x7FC00000u;
	const std::vector<std::pair<size_t, uint32_t>> faults = {
			{0, 4},			   // unknown clip
			{2, 3},			   // unknown loop mode
			{3, nan},		   // speed
			{4, nan},		   // phase
			{6, 0x7FF00000u},  // moment
			{3, 0x7149F2CAu},  // finite, yet absurd: speed, phase, moment, and fade
			{4, 0x7149F2CAu},
			{6, 0x7E37E43Cu},
			{7, 0x7149F2CAu},
			{7, nan},		   // fade
			{7, 0xBF800000u},  // negative fade
	};
	for (const auto& [word, value] : faults) {
		std::vector<uint32_t> words = valid;
		words[word] = value;
		EXPECT_FALSE(playback.apply(shared, words.data())) << "word " << word;
	}
	EXPECT_FALSE(speed.apply(shared, &nan));
	EXPECT_TRUE(speed.apply(shared, &one));
}

TEST_F(NetAnimation, DeclarationsAreCheckedAndSaved) {
	NetworkAnimationComponent shared;
	shared.shareFloat("speed");
	shared.shareLayerWeight("speed");  // layers have names of their own
	EXPECT_THROW(shared.shareInt("speed"), std::invalid_argument);
	EXPECT_THROW(shared.shareBool(""), std::invalid_argument);

	registerActor(true);
	Machine& server = host();
	WorldObject* actor = server.system.replication().spawn("actor", {}, {1, 0, 0, 0});
	auto* loaded = findIn<NetworkAnimationComponent>(*actor);
	ASSERT_NE(loaded, nullptr);
	EXPECT_TRUE(loaded->getOwnerDrives());
	ASSERT_EQ(loaded->getShared().size(), 5u);
	EXPECT_EQ(loaded->getShared()[3].name, "jump");
	EXPECT_EQ(loaded->getShared()[3].kind, NetworkAnimationComponent::Kind::Trigger);
	EXPECT_THROW(loaded->shareFloat("late"), std::logic_error);
}

TEST(PlaybackClockPhase, ReturnsToEitherLegOfAPingPongClip) {
	PlaybackClock clock(2.0f);
	clock.setLoopMode(LoopMode::PingPong);
	clock.advance(3.0f);
	EXPECT_FLOAT_EQ(clock.getTime(), 1.0f);
	EXPECT_FLOAT_EQ(clock.getPhase(), 3.0f);
	PlaybackClock copy(2.0f);
	copy.setLoopMode(LoopMode::PingPong);
	copy.seekPhase(clock.getPhase());
	copy.advance(0.5f);
	clock.advance(0.5f);
	EXPECT_FLOAT_EQ(copy.getTime(), clock.getTime());
	EXPECT_FLOAT_EQ(copy.getPhase(), 3.5f);
}
