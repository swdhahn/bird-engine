#include <gtest/gtest.h>

#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "Application.h"
#include "ApplicationConfig.h"
#include "events/EventBus.h"
#include "physics/CollisionShape.h"
#include "physics/PhysicsWorld.h"
#include "physics/RigidBodyComponent.h"
#include "platform/Clock.h"
#include "renders/generic/Texture.h"
#include "scene/Scene.h"
#include "scene/components/ProcessScript.h"
#include "scene/components/Script.h"

using namespace bird;

namespace {

/** Records what a game script observes on a machine without graphics. */
struct Observations {
	int steps = 0;
	int frames = 0;
	/** Frames whose script saw the interpolation factor of an earlier frame. */
	int staleFrames = 0;
	uint64_t lastTick = 0;
	NetRole roleAtInit = NetRole::Offline;
	std::vector<std::string> events;
};

class ProbeScript : public ProcessScript<Scene> {
   public:
	ProbeScript(Application& app, Observations& seen) : m_app(app), m_seen(seen) {}

	void init() override {
		m_seen.roleAtInit = m_app.getNetSession().role();
		for (const char* name : {"net.connected", "net.peer_joined", "net.peer_left"}) {
			EventBus::getGlobal()->subscribe(
					name, [this, name](const EventPayload&) { m_seen.events.push_back(name); });
		}
	}
	void physicsProcess(float) override {
		m_seen.steps++;
		m_seen.lastTick = m_app.getPhysicsClock().getTick();
	}
	void process(float) override {
		m_seen.frames++;
		const float alpha = object()->getPhysicsWorld()->getInterpolationAlpha();
		if (alpha != m_app.getPhysicsClock().getAlpha()) m_seen.staleFrames++;
	}

   private:
	Application& m_app;
	Observations& m_seen;
};

/** The application's entry script, which attaches the probe. */
class EntryScript : public Script<Scene> {
   public:
	EntryScript(Application& app, Observations& seen) : m_app(app), m_seen(seen) {}
	void init() override {
		object()->addComponent(std::make_unique<ProbeScript>(m_app, m_seen));
	}

   private:
	Application& m_app;
	Observations& m_seen;
};

ServerSettings localServer() {
	ServerSettings settings;
	settings.bindAddress = "127.0.0.1";
	settings.port = 0;
	settings.dedicated = true;
	settings.scene = "arena";
	return settings;
}

JoinSettings joinLocal(uint16_t port) {
	JoinSettings join;
	join.host = "127.0.0.1";
	join.port = port;
	return join;
}

/** Runs the application beside a bare session until a condition holds. */
bool runUntil(Application& app, NetSession& other, const std::function<bool()>& done) {
	const double limit = platform::now() + 10.0;
	while (!done()) {
		const double now = platform::now();
		if (now > limit) return false;
		app.tick();
		other.poll(now);
		other.flush(now);
		platform::sleep(0.002);
	}
	return true;
}

}  // namespace

/** Builds a level before attaching it, as a game or a Dart script may. */
class LevelBuilderScript : public Script<Scene> {
   public:
	explicit LevelBuilderScript(RigidBodyComponent*& body) : m_body(body) {}
	void init() override {
		auto level = std::make_unique<Scene>();
		auto crate = std::make_unique<WorldObject>();
		auto body = std::make_unique<RigidBodyComponent>(CollisionShape::box(Vector3(0.5f)));
		m_body = body.get();
		crate->addComponent(std::move(body));
		Scene* levelScene = level.get();
		level->addChild(std::move(crate));
		// Not in the tree yet: the crate must not have made a world of its own.
		EXPECT_FALSE(levelScene->ownsPhysicsWorld());
		EXPECT_FALSE(m_body->isInWorld());
		object()->addChild(std::move(level));
		EXPECT_FALSE(levelScene->ownsPhysicsWorld());
	}

   private:
	RigidBodyComponent*& m_body;
};

TEST(HeadlessApplication, ASceneFilledBeforeItIsAttachedJoinsTheRootPhysicsWorld) {
	ApplicationConfig config;
	config.headless = true;
	Application app(config);
	RigidBodyComponent* body = nullptr;
	app.start(new LevelBuilderScript(body));
	ASSERT_NE(body, nullptr);
	ASSERT_TRUE(body->isInWorld());
	EXPECT_EQ(app.getRootScene()->getPhysicsWorld()->getBodyCount(), 1u);
	app.tick();
	app.deinit();
}

TEST(HeadlessApplication, HostsWithoutGraphicsEvenWhilePaused) {
	ApplicationConfig config;
	config.headless = true;
	config.server = localServer();
	Application app(config);
	Observations seen;
	app.start(new EntryScript(app, seen));
	EXPECT_EQ(app.getGraphicsPipeline(), nullptr);
	EXPECT_EQ(app.getRendererName(), "headless");
	EXPECT_EQ(app.getUIManager(), nullptr);
	EXPECT_EQ(app.getCamera(), nullptr);
	EXPECT_EQ(seen.roleAtInit, NetRole::Host);

	NetSession client;
	client.join(joinLocal(app.getNetSession().localEndpoint().port));
	app.setSimulationPaused(true);
	EXPECT_TRUE(runUntil(app, client, [&] { return client.active(); }));
	EXPECT_EQ(client.settings().scene, "arena");
	EXPECT_EQ(seen.steps, 0);

	app.setSimulationPaused(false);
	EXPECT_TRUE(runUntil(app, client, [&] { return seen.steps >= 5; }));
	EXPECT_EQ(seen.lastTick, static_cast<uint64_t>(seen.steps));

	client.close();
	EXPECT_TRUE(runUntil(app, client, [&] { return seen.events.size() == 2; }));
	EXPECT_EQ(seen.events, (std::vector<std::string>{"net.peer_joined", "net.peer_left"}));
	app.deinit();
}

TEST(HeadlessApplication, ScriptsSeeTheInterpolationOfTheirFrame) {
	ApplicationConfig config;
	config.headless = true;
	Application app(config);
	Observations seen;
	app.start(new EntryScript(app, seen));
	for (int frame = 0; frame < 20; frame++) {
		platform::sleep(0.003);
		app.tick();
	}
	EXPECT_GE(seen.frames, 20);
	EXPECT_LE(seen.staleFrames, 1) << "only the frame that creates the physics world";
	app.deinit();
}

TEST(HeadlessApplication, JoinsFromItsConfiguration) {
	NetSession host;
	host.host(localServer());
	ApplicationConfig config;
	config.headless = true;
	config.join = joinLocal(host.localEndpoint().port);
	Application app(config);
	Observations seen;
	app.start(new EntryScript(app, seen));
	EXPECT_EQ(seen.roleAtInit, NetRole::Client);
	EXPECT_TRUE(runUntil(app, host, [&] { return !seen.events.empty(); }));
	EXPECT_EQ(seen.events, std::vector<std::string>{"net.connected"});
	app.deinit();
	host.poll(platform::now());
	EXPECT_TRUE(host.roster().empty());	 // deinit() said goodbye
}

TEST(HeadlessApplication, RunPacesStepsUntilAskedToQuit) {
	ApplicationConfig config;
	config.headless = true;
	Application app(config);
	Observations seen;
	std::thread quitter([&app] {
		platform::sleep(1.0);
		app.requestQuit();
	});
	app.init(new EntryScript(app, seen));
	quitter.join();
	// One second at 60 Hz, less startup; an unpaced loop would do no more.
	EXPECT_GT(seen.steps, 20);
	EXPECT_LE(seen.steps, 62);
}

TEST(HeadlessApplication, RefusesToHostAndJoin) {
	ApplicationConfig config;
	config.server = localServer();
	config.join = joinLocal(1);
	EXPECT_THROW(Application{config}, std::invalid_argument);
}

TEST(HeadlessApplication, TexturesExistWithoutGraphics) {
	ASSERT_EQ(currentGraphicsPipeline(), GRAPHICS_PIPELINE_NONE);
	const auto texture = TextureBuilder(new uint8_t[16](), 2, 2, FORMAT_8RGBA).build();
	EXPECT_EQ(texture->getWidth(), 2u);
	const uint8_t pixel[4] = {};
	EXPECT_NO_THROW(texture->updateRegion(0, 0, 1, 1, pixel));
}
