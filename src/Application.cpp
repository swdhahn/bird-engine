//
// Created by student on 10/5/23.
//

#include "Application.h"

#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <utility>

#include "ApplicationConfig.h"
#include "animation/AnimationSystem.h"
#include "audio/AudioSystem.h"
#include "diagnostics/Logger.h"
#include "diagnostics/Profiler.h"
#include "events/EventBus.h"
#include "LocalPlaytest.h"
#include "NetworkStatsPanel.h"
#include "ServerConsole.h"
#include "network/NetErrors.h"
#include "network/NetworkSystem.h"
#include "network/identity/DeviceIdentity.h"
#include "platform/Clock.h"
#include "platform/Log.h"
#include "renders/Window.h"
#include "renders/generic/GraphicsBackend.h"
#include "scene/2D/UIManager.h"
#include "scene/Scene.h"
#include "scene/components/Component.h"
#include "scene/components/ProcessScript.h"
#include "scene/components/Script.h"
#include "world/WorldStreamer.h"

namespace bird {

Input* INPUT = nullptr;
ResourceManager* RESOURCE_MANAGER = nullptr;
Application* APPLICATION = nullptr;
AnimationSystem* ANIMATION_SYSTEM = nullptr;
EventBus* EVENT_BUS = nullptr;
AudioSystem* AUDIO_SYSTEM = nullptr;

Application::Application() : Application(ApplicationConfig{}) {}

Application::Application(ApplicationConfig config)
	: m_config(_own_mk<ApplicationConfig>(std::move(config))) {
	if (m_config->server && m_config->join) {
		throw std::invalid_argument("Application: cannot host and join at once");
	}
}

Application::~Application() {}

void Application::init(ScriptComponent* script) {
	start(script);
	run();
}

void Application::start(ScriptComponent* script) {
	if (!diag::Logger::get().isInitialized()) {
		diag::Logger::get().init();
	}
	const double startTime = platform::now();
	auto stage = [startTime](const char* what) {
		char elapsed[32];
		std::snprintf(elapsed, sizeof(elapsed), "%.1f",
					  platform::now() - startTime);
		platform::log(platform::LogLevel::Info,
					  std::string("Startup +") + elapsed + " s: " + what);
	};
	// The pipeline loads its shaders through the cache during init(); the
	// cache's own init() needs the context that the pipeline creates.
	RESOURCE_MANAGER = new ResourceManager();
	if (isHeadless()) {
		// Meshes and textures then keep to the CPU; see HostMesh.
		setCurrentGraphicsPipeline(GRAPHICS_PIPELINE_NONE);
	} else {
		m_graphicsPipeline = graphicsBackend(m_config->renderer).createPipeline();
		m_graphicsPipeline->init();
		RESOURCE_MANAGER->init();
	}
#ifdef BIRD_ENABLE_HOT_RELOAD
	if (!isHeadless() && !std::getenv("BIRD_DISABLE_HOT_RELOAD")) {
		hotreload::HotReloadConfig hrConfig;
		hrConfig.watchDirectory = ResourceManager::RESOURCE_PATH + "assets";
		RESOURCE_MANAGER->enableHotReload(hrConfig);
	}
#endif
	APPLICATION = this;
	stage(isHeadless() ? "headless" : "graphics ready");

	INPUT = new Input(isHeadless() ? nullptr : m_graphicsPipeline->getWindow().get());
	ANIMATION_SYSTEM = new AnimationSystem();
	EVENT_BUS = new EventBus();
	AUDIO_SYSTEM = new AudioSystem();
	AudioSystemConfig audioConfig;
	audioConfig.noDevice = isHeadless();
	AUDIO_SYSTEM->init(audioConfig);
	if (!isHeadless()) {
		m_uiManager = new UIManager();
		m_uiManager->init(RESOURCE_MANAGER->loadFont(UIManager::kDefaultFontPath),
						  m_graphicsPipeline->getWindow().get());
		// The compositor may already have resized the window (e.g. tiling).
		handleResize();
		stage("UI ready");
	}

	// Before the scene: bodies and nav agents are created as soon as objects are added.
	m_physicsServer = _own_mk<PhysicsServer>();
	m_navServer = _own_mk<NavServer>();

	// Before the scene, so scripts see their role, and a taken port fails early.
	m_networkSystem = _own_mk<NetworkSystem>(*EVENT_BUS);
	try {
		m_networkSystem->session().registerIdentityProvider(
				std::make_shared<DeviceIdentity>(DeviceIdentity::defaultPath()));
	} catch (const NetError& error) {
		platform::log(platform::LogLevel::Warning,
				std::string("Servers will not recognize this player again: ") + error.what());
	}
	openConfiguredSession();

	m_scene = new Scene();
	m_networkSystem->setScene(m_scene);
	m_scene->addComponent(std::unique_ptr<ScriptComponent>(script));
	stage("loading scene");
	m_scene->init(nullptr);
	stage("scene ready");

	m_lastFrameTime = platform::now();
	m_startTime = m_lastFrameTime;
	m_fpsWindowStart = m_lastFrameTime;
}

void Application::run() {
	while (!shouldQuit()) {
		tick();
		if (isHeadless() && m_networkSystem->session().replaying() == nullptr) waitForNextStep();
	}

	deinit();
}

bool Application::shouldQuit() const {
	return m_quitRequested ||
		   (m_graphicsPipeline && m_graphicsPipeline->getWindow()->shouldWindowClose());
}

void Application::waitForNextStep() const {
	const double pending =
			(m_physicsClock.getStep() - m_physicsClock.getAccumulator()) /
			m_physicsClock.getTimeScale();
	platform::sleep(m_lastFrameTime + pending - platform::now());
}

void Application::openConfiguredSession() {
	NetSession& session = m_networkSystem->session();
	if (m_config->server) {
		session.host(*m_config->server);
		platform::log(platform::LogLevel::Info,
				"Hosting '" + session.settings().name + "' at " +
						session.localEndpoint().toString() + ", key " +
						session.serverFingerprint());
		if (isHeadless()) {
			m_console = _own_mk<ServerConsole>(*m_networkSystem, [this] { requestQuit(); });
			m_console->open();
		}
	} else if (m_config->join) {
		session.join(*m_config->join);
		// Destroying the settings wipes their copy of the password.
		m_config->join.reset();
	} else if (!m_config->replayFile.empty()) {
		session.replay(std::make_unique<SessionReplay>(m_config->replayFile));
		platform::log(platform::LogLevel::Info, "Replaying " + m_config->replayFile);
	}
	if (!m_config->recordingFile.empty()) {
		session.record(m_config->recordingFile);
		platform::log(platform::LogLevel::Warning,
				"Recording this session, player names and messages included, into " +
						m_config->recordingFile);
	}
}

std::optional<double> Application::beginFrame() {
	const NetSession& session = m_networkSystem->session();
	double seconds = platform::now();
	// Even steps, so that captures of separate runs show the same moment.
	static const char* const step = std::getenv("BIRD_FRAME_STEP");
	if (step) seconds = m_lastFrameTime + std::atof(step);
	if (SessionReplay* replay = session.replaying()) {
		if (!replay->nextFrame()) return std::nullopt;
		if (!m_recordedFrames) m_replayOffset = seconds - replay->seconds();
		// For an audience, at the original pace; otherwise as fast as possible.
		if (!isHeadless()) platform::sleep(replay->seconds() + m_replayOffset - seconds);
		seconds = replay->seconds();
	}
	if (!m_recordedFrames && (session.recording() || session.replaying() != nullptr)) {
		// How long this machine took to load must not influence the simulation.
		m_recordedFrames = true;
		m_lastFrameTime = seconds;
	}
	return seconds;
}

void Application::startPlaytest(int players) {
	NetSession& session = getNetSession();
	stopPlaytest();
	m_playtest = _own_mk<LocalPlaytest>(session, *m_config, players);
}

void Application::stopPlaytest() {
	m_playtest.reset();
}

void Application::setNetworkStatsVisible(bool visible) {
	if (m_uiManager == nullptr || visible == isNetworkStatsVisible()) return;
	if (visible) {
		m_networkStats = _own_mk<NetworkStatsPanel>(*m_uiManager->getRoot());
	} else {
		m_networkStats.reset();
	}
}

bool Application::isHeadless() const {
	return m_config->headless;
}

NetworkSystem& Application::getNetworkSystem() {
	if (!m_networkSystem) throw std::logic_error("Application: no network before start()");
	return *m_networkSystem;
}

NetSession& Application::getNetSession() {
	if (!m_networkSystem) throw std::logic_error("Application: no session before start()");
	return m_networkSystem->session();
}

RemoteCalls& Application::getRemoteCalls() {
	if (!m_networkSystem) throw std::logic_error("Application: no remote calls before start()");
	return m_networkSystem->calls();
}

LevelSystem& Application::getLevels() {
	if (!m_networkSystem) throw std::logic_error("Application: no levels before start()");
	return m_networkSystem->levels();
}

ReplicationSystem& Application::getReplication() {
	if (!m_networkSystem) throw std::logic_error("Application: no replication before start()");
	return m_networkSystem->replication();
}

void Application::tick() {
	PROFILE_FRAME();
#ifdef BIRD_ENABLE_HOT_RELOAD
	if (RESOURCE_MANAGER) {
		RESOURCE_MANAGER->pollHotReloads();
	}
#endif

	const std::optional<double> begun = beginFrame();
	if (!begun) {
		platform::log(platform::LogLevel::Info, "The replay is over");
		requestQuit();
		return;
	}
	const double frameTime = *begun;
	const float delta = static_cast<float>(frameTime - m_lastFrameTime);
	m_lastFrameTime = frameTime;
	m_lastDelta = delta;

	if (m_graphicsPipeline) {
		if (m_graphicsPipeline->getCamera()->needsMatrixUpdate()) {
			m_graphicsPipeline->getCamera()->updateTransformationMatrix();
		}

		// Debug lines are rebuilt every frame (physics first, then scripts).
		m_graphicsPipeline->getDebugDraw().clear();
	}

	// Outside the fixed steps: a paused game must still answer its peers.
	{
		PROFILE_SCOPE("NetworkReceive");
		m_networkSystem->receive(frameTime);
		if (m_console) m_console->update();
	}

	// PHYSICS SECTION: zero or more fixed steps (skipped while paused)
	{
		PROFILE_SCOPE("Physics");
		if (!m_simulationPaused) {
			const int physicsSteps = m_physicsClock.advance(delta);
			const float fixedStep = m_physicsClock.getStep();
			for (int step = 0; step < physicsSteps; step++) {
				m_physicsClock.beginStep();
				m_networkSystem->replication().beforeStep(fixedStep);
				m_processableScripts.forEach([fixedStep](ProcessScriptComponent& s) {
					s.physicsProcess(fixedStep);
				});
				m_physicsServer->step(fixedStep);
				m_networkSystem->replication().afterStep();
			}
			// Before events and scripts, which read interpolated positions.
			const float alpha = m_physicsInterpolation ? m_physicsClock.getAlpha() : 1.0f;
			for (PhysicsWorld* world : m_physicsServer->getWorlds()) {
				world->setInterpolationAlpha(alpha);
			}
		}
		if (m_physicsDebugDraw && m_graphicsPipeline) {
			Camera* camera = m_graphicsPipeline->getCamera();
			const WorldVector3 eye = camera ? camera->getWorldPosition() : WorldVector3(0.0);
			for (PhysicsWorld* world : m_physicsServer->getWorlds()) {
				world->debugDraw(m_graphicsPipeline->getDebugDraw(),
								 m_physicsDebugSettings, eye);
			}
		}
	}

	// EVENT BUS SECTION: dispatch queued events after physics, before scripts.
	if (EVENT_BUS) EVENT_BUS->dispatchQueued();

	// PROCESS SECTION
	if (m_uiManager) {
		PROFILE_SCOPE("UI");
		if (m_networkStats) {
			m_networkStats->update(m_networkSystem->session(), m_networkSystem->replication(),
					frameTime);
		}
		m_uiManager->process(delta);
	}
	if (m_editorTickCallback) {
		m_editorTickCallback(delta);
	}
	// Simulation (scripts, navigation and world animations) freezes while
	// paused; UI, the editor, matrices, audio and rendering keep running.
	if (!m_simulationPaused) {
		PROFILE_SCOPE("Scripts");
		m_processableScripts.forEach(
			[delta](ProcessScriptComponent& s) { s.process(delta); });
	}
	{
		PROFILE_SCOPE("NetworkTransmit");
		m_networkSystem->transmit(frameTime, m_physicsClock.getSimulationSeconds());
	}
	// Before matrices update, so cells activated now draw this frame.
	WorldStreamer::_updateAll();
	// After scripts (animation and navigation win over script-written transforms
	// for the frame), before matrices update and skinning palettes upload.
	{
		PROFILE_SCOPE("Navigation");
		if (!m_simulationPaused) {
			m_navServer->step(delta);
		}
		if (m_navDebugDraw && m_graphicsPipeline) {
			for (NavWorld* world : m_navServer->getWorlds()) {
				world->debugDraw(m_graphicsPipeline->getDebugDraw(),
								 m_navDebugSettings);
			}
		}
	}
	if (!m_simulationPaused) {
		PROFILE_SCOPE("Animation");
		ANIMATION_SYSTEM->tick(delta);
	}

	{
		PROFILE_SCOPE("SceneUpdate");
		WorldObject::_updateDirtyTransforms();
		// After matrix updates: draw moving bodies between their last two
		// physics poses so motion is smooth at any frame rate.
		if (!m_simulationPaused && m_physicsInterpolation) {
			for (PhysicsWorld* world : m_physicsServer->getWorlds()) {
				world->interpolate(m_physicsClock.getAlpha());
			}
		}
	}
	// After scene transforms and physics interpolation: sync 3D listener and
	// audio sources to their final frame poses and retire finished one-shots.
	if (AUDIO_SYSTEM) {
		AUDIO_SYSTEM->tick(delta);
	}
	// PROCESS SECTION END

	if (m_graphicsPipeline) {
		PROFILE_SCOPE("Render");
		m_graphicsPipeline->setFrameTime(frameTime - m_startTime, delta);
		m_graphicsPipeline->renderRootScene(m_scene);
	}
	m_framesThisSecond++;
	if (!isHeadless() && m_fpsWindowStart + 1.0 < platform::now()) {
		platform::log(platform::LogLevel::Info,
					  "FPS: " + std::to_string(m_framesThisSecond));
		m_framesThisSecond = 0;
		m_fpsWindowStart = platform::now();
	}
	INPUT->tick();
	if (m_graphicsPipeline) {
		PROFILE_SCOPE("Present");
		Window* window = m_graphicsPipeline->getWindow().get();
		m_graphicsPipeline->present();
		window->pollEvents();
		handleResize();
	}
}

std::string Application::getRendererName() const {
	return activeGraphicsBackend().name();
}

FrameStats Application::getFrameStats() const {
	FrameStats stats = m_graphicsPipeline ? m_graphicsPipeline->getFrameStats()
										  : FrameStats{};
	stats.frameMilliseconds = m_lastDelta * 1000.0f;
	return stats;
}

void Application::processScene(Scene* scene, float delta) {
	for (auto& obj : scene->getChildren()) {
		if (obj->needsMatrixUpdate()) {
			obj->updateTransformationMatrix();
		}
	}
	for (auto& obj : scene->getChildrenScenes()) {
		processScene(obj, delta);
	}
}

void Application::addProcessableScript(ProcessScriptComponent* script) {
	m_processableScripts.add(script);
}

void Application::removeProcessableScript(ProcessScriptComponent* script) {
	m_processableScripts.remove(script);
}

void Application::deinit() {
	m_scene->deinit();
	m_networkSystem->setScene(nullptr);
	// Scenes own their physics and nav worlds, which must die before the servers.
	delete m_scene;
	m_scene = nullptr;
	m_navServer.reset();
	m_physicsServer.reset();
	m_playtest.reset();
	m_networkStats.reset();
	// Tells the peers goodbye; scripts may still have queued messages above.
	m_networkSystem.reset();
	// After the scene: destroyed objects cancel their own animations and
	// audio, and unsubscribe their event listeners.
	delete EVENT_BUS;
	EVENT_BUS = nullptr;
	delete ANIMATION_SYSTEM;
	ANIMATION_SYSTEM = nullptr;
	delete AUDIO_SYSTEM;
	AUDIO_SYSTEM = nullptr;

	if (m_uiManager) {
		m_uiManager->deinit();
		delete m_uiManager;
		m_uiManager = nullptr;
	}
	delete INPUT;
	INPUT = nullptr;
#ifdef BIRD_ENABLE_HOT_RELOAD
	if (RESOURCE_MANAGER) {
		RESOURCE_MANAGER->disableHotReload();
	}
#endif
	if (m_graphicsPipeline) {
		// Cached assets own GPU objects, which must not outlive the device.
		delete RESOURCE_MANAGER;
		RESOURCE_MANAGER = nullptr;
		m_graphicsPipeline->cleanUp();
		m_graphicsPipeline.reset();
	}
	APPLICATION = nullptr;
	diag::Logger::get().flush();
}
void Application::setCamera(bird::Camera* camera) {
	if (m_graphicsPipeline) m_graphicsPipeline->setCamera(camera);
}
bird::Camera* Application::getCamera() {
	return m_graphicsPipeline ? m_graphicsPipeline->getCamera() : nullptr;
}

GraphicsPipeline* Application::getGraphicsPipeline() {
	return m_graphicsPipeline.get();
}

void Application::handleResize() {
	Window* window = m_graphicsPipeline->getWindow().get();
	if (!window->pollResize()) return;
	m_graphicsPipeline->resize(
		window->getFramebufferWidth(), window->getFramebufferHeight(),
		window->getWidth(), window->getHeight());
	m_uiManager->setViewportSize(window->getWidth(), window->getHeight());
}

PhysicsServer* Application::getPhysicsServer() {
	return m_physicsServer.get();
}

NavServer* Application::getNavServer() {
	return m_navServer.get();
}

FixedStepClock& Application::getPhysicsClock() {
	return m_physicsClock;
}

UIManager* Application::getUIManager() {
	return m_uiManager;
}

AudioSystem* Application::getAudioSystem() {
	return AUDIO_SYSTEM;
}

}  // namespace bird
//
