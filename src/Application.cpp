//
// Created by student on 10/5/23.
//

#include "Application.h"

#include <cstdio>
#include <cstdlib>

#include "animation/AnimationSystem.h"
#include "audio/AudioSystem.h"
#include "diagnostics/Logger.h"
#include "diagnostics/Profiler.h"
#include "events/EventBus.h"
#include "platform/Clock.h"
#include "platform/Log.h"
#include "renders/Window.h"
#include "renders/opengl/GLPipeline.h"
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

Application::Application() {}

Application::~Application() {}

void Application::init(Script<Scene>* script) {
	start(script);
	run();
}

void Application::start(Script<Scene>* script) {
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
	m_graphicsPipeline = new gl::GLPipeline();
	m_graphicsPipeline->init();
	RESOURCE_MANAGER->init();
#ifdef BIRD_ENABLE_HOT_RELOAD
	if (!std::getenv("BIRD_DISABLE_HOT_RELOAD")) {
		hotreload::HotReloadConfig hrConfig;
		hrConfig.watchDirectory = ResourceManager::RESOURCE_PATH + "assets";
		RESOURCE_MANAGER->enableHotReload(hrConfig);
	}
#endif
	APPLICATION = this;
	stage("graphics ready");

	INPUT = new Input(m_graphicsPipeline->getWindow().get());
	ANIMATION_SYSTEM = new AnimationSystem();
	EVENT_BUS = new EventBus();
	AUDIO_SYSTEM = new AudioSystem();
	AUDIO_SYSTEM->init();
	m_uiManager = new UIManager();
	m_uiManager->init(RESOURCE_MANAGER->loadFont(UIManager::kDefaultFontPath),
					  m_graphicsPipeline->getWindow().get());
	// The compositor may already have resized the window (e.g. tiling).
	handleResize();
	stage("UI ready");

	// Before the scene: bodies and nav agents are created as soon as objects are added.
	m_physicsServer = _own_mk<PhysicsServer>();
	m_navServer = _own_mk<NavServer>();

	m_scene = new Scene();
	m_scene->addComponent(std::unique_ptr<Script<Scene>>(script));
	stage("loading scene");
	m_scene->init(nullptr);
	stage("scene ready");

	m_lastFrameTime = platform::now();
	m_startTime = m_lastFrameTime;
	m_fpsWindowStart = m_lastFrameTime;
}

void Application::run() {
	while (!m_graphicsPipeline->getWindow()->shouldWindowClose()) {
		tick();
	}

	deinit();
}

void Application::tick() {
	PROFILE_FRAME();
#ifdef BIRD_ENABLE_HOT_RELOAD
	if (RESOURCE_MANAGER) {
		RESOURCE_MANAGER->pollHotReloads();
	}
#endif

	const double frameTime = platform::now();
	const float delta = static_cast<float>(frameTime - m_lastFrameTime);
	m_lastFrameTime = frameTime;
	m_lastDelta = delta;

	if (m_graphicsPipeline->getCamera()->needsMatrixUpdate()) {
		m_graphicsPipeline->getCamera()->updateTransformationMatrix();
	}

	// Debug lines are rebuilt every frame (physics first, then scripts).
	m_graphicsPipeline->getDebugDraw().clear();

	// PHYSICS SECTION: zero or more fixed steps (skipped while paused)
	{
		PROFILE_SCOPE("Physics");
		if (!m_simulationPaused) {
			const int physicsSteps = m_physicsClock.advance(delta);
			const float fixedStep = m_physicsClock.getStep();
			for (int step = 0; step < physicsSteps; step++) {
				m_processableScripts.forEach([fixedStep](ProcessScriptComponent& s) {
					s.physicsProcess(fixedStep);
				});
				m_physicsServer->step(fixedStep);
			}
			// Before events and scripts, which read interpolated positions.
			const float alpha = m_physicsInterpolation ? m_physicsClock.getAlpha() : 1.0f;
			for (PhysicsWorld* world : m_physicsServer->getWorlds()) {
				world->setInterpolationAlpha(alpha);
			}
		}
		if (m_physicsDebugDraw) {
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
	{
		PROFILE_SCOPE("UI");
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
	// Before matrices update, so cells activated now draw this frame.
	WorldStreamer::_updateAll();
	// After scripts (animation and navigation win over script-written transforms
	// for the frame), before matrices update and skinning palettes upload.
	{
		PROFILE_SCOPE("Navigation");
		if (!m_simulationPaused) {
			m_navServer->step(delta);
		}
		if (m_navDebugDraw) {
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

	{
		PROFILE_SCOPE("Render");
		m_graphicsPipeline->setFrameTime(frameTime - m_startTime, delta);
		m_graphicsPipeline->renderRootScene(m_scene);
	}
	m_framesThisSecond++;
	if (m_fpsWindowStart + 1.0 < platform::now()) {
		platform::log(platform::LogLevel::Info,
					  "FPS: " + std::to_string(m_framesThisSecond));
		m_framesThisSecond = 0;
		m_fpsWindowStart = platform::now();
	}
	INPUT->tick();
	{
		PROFILE_SCOPE("Present");
		Window* window = m_graphicsPipeline->getWindow().get();
		window->present();
		window->pollEvents();
		handleResize();
	}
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
	// Scenes own their physics and nav worlds, which must die before the servers.
	delete m_scene;
	m_scene = nullptr;
	m_navServer.reset();
	m_physicsServer.reset();
	// After the scene: destroyed objects cancel their own animations and
	// audio, and unsubscribe their event listeners.
	delete EVENT_BUS;
	EVENT_BUS = nullptr;
	delete ANIMATION_SYSTEM;
	ANIMATION_SYSTEM = nullptr;
	delete AUDIO_SYSTEM;
	AUDIO_SYSTEM = nullptr;

	m_uiManager->deinit();
	delete m_uiManager;
	delete INPUT;
#ifdef BIRD_ENABLE_HOT_RELOAD
	if (RESOURCE_MANAGER) {
		RESOURCE_MANAGER->disableHotReload();
	}
#endif
	m_graphicsPipeline->cleanUp();
	delete m_graphicsPipeline;
	diag::Logger::get().flush();
}
void Application::setCamera(bird::Camera* camera) {
	m_graphicsPipeline->setCamera(camera);
}
bird::Camera* Application::getCamera() {
	return m_graphicsPipeline->getCamera();
}

GraphicsPipeline* Application::getGraphicsPipeline() {
	return m_graphicsPipeline;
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
