//
// Created by student on 10/5/23.
//

#ifndef BIRD_APPLICATION_H
#define BIRD_APPLICATION_H

#include <algorithm>
#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "navigation/NavServer.h"
#include "renders/generic/FrameStats.h"
#include "util/IterationSafeList.h"
#include "navigation/NavTypes.h"
#include "navigation/NavWorld.h"
#include "physics/FixedStepClock.h"
#include "physics/PhysicsServer.h"
#include "physics/PhysicsWorld.h"
#include "renders/GraphicsPipeline.h"
#include "renders/GraphicsPipeline.h"
#include "scene/components/ProcessScript.h"
#include "scene/components/Script.h"
#include "util/Input.h"
#include "util/Memory.hpp"
#include "util/ResourceManager.h"

namespace bird {

class UIManager;
class AudioSystem;
class LevelSystem;
class NetSession;
class RemoteCalls;
class ReplicationSystem;
class LocalPlaytest;
class NetworkStatsPanel;
class NetworkSystem;
class ServerConsole;
struct ApplicationConfig;

/**
 * Central engine orchestrator.
 *
 * Manages the lifecycle of core engine systems: graphics pipeline, window
 * event handling, input system, asset/resource manager, 2D UI manager,
 * and the active scene hierarchy. Runs the main frame loop and coordinates
 * per-frame script ticking and scene rendering.
 */
class Application {
   public:
	Application();
	/**
	 * @param config Headless mode and an initial network session.
	 * @throws std::invalid_argument when the config both hosts and joins.
	 */
	BIRD_NO_EXPORT explicit Application(ApplicationConfig config);
	~Application();

	/**
	 * Initializes engine systems and enters the main loop.
	 *
	 * Instantiates the default graphics pipeline (OpenGL), initializes windowing,
	 * input callbacks, resource cache, and 2D UI manager. Creates the root Scene,
	 * attaches the provided entry script, and begins the frame loop in run().
	 *
	 * @param script User application entry script; ownership is transferred
	 *               to the root Scene.
	 */
	void init(ScriptComponent* script);

	/**
	 * Initializes every engine system and the root scene like init(), but
	 * returns instead of entering the frame loop. Platforms that own their
	 * event loop call start() once, then tick() per frame, then deinit().
	 *
	 * @param script User application entry script; ownership is transferred
	 *               to the root Scene.
	 */
	void start(ScriptComponent* script);

	/**
	 * Tears down engine systems and releases allocated resources.
	 */
	void deinit();

	/**
	 * Runs tick() until the window asks to close or requestQuit() is called,
	 * then calls deinit(). A headless application sleeps between fixed steps.
	 */
	void run();

	/** Ends run() after the current frame. Safe from any thread and from signal handlers. */
	void requestQuit() { m_quitRequested = true; }

	/** True without a window, renderer, or UI, as on a dedicated server. */
	bool isHeadless() const;

	/** The multiplayer system, which holds everything below. @throws std::logic_error before start(). */
	NetworkSystem& getNetworkSystem();

	/** The multiplayer session; offline until it hosts or joins. Valid after start(). */
	BIRD_NO_EXPORT NetSession& getNetSession();

	/** Spawns objects that exist on every machine of the session. Valid after start(). */
	BIRD_NO_EXPORT ReplicationSystem& getReplication();

	/** Changes the level for every player. Valid after start(). */
	BIRD_NO_EXPORT LevelSystem& getLevels();

	/** Functions that machines of the session run on one another. Valid after start(). */
	BIRD_NO_EXPORT RemoteCalls& getRemoteCalls();

	/**
	 * Starts further copies of this game that join as players, to try
	 * multiplayer on one computer. Hosts for this computer only, unless a
	 * session is already hosted. Copies load saved files, not unsaved edits.
	 * Replaces an earlier playtest. Valid after start().
	 * @param players Copies to start, 1 to 8.
	 * @throws std::invalid_argument for another number.
	 * @throws std::logic_error on a client, or when the session has a password.
	 * @throws std::runtime_error when a copy cannot start.
	 */
	void startPlaytest(int players);
	/** Ends the copies, and the session if startPlaytest() began it. */
	void stopPlaytest();

	/** Shows or hides players, delays, losses, and traffic. No effect when headless. */
	void setNetworkStatsVisible(bool visible);
	bool isNetworkStatsVisible() const { return m_networkStats != nullptr; }

	/**
	 * Advances the engine by exactly one frame. run() calls this in a loop
	 * on desktop; platforms that own their event loop (Android, iOS, the
	 * Web) call it once per display frame instead.
	 *
	 * Each frame:
	 * 1. Computes delta time from the platform clock.
	 * 2. Updates camera matrices if dirty.
	 * 3. Receives network messages, even while the simulation is paused, then
	 *    steps physics at its fixed rate.
	 * 4. Dispatches queued events on EVENT_BUS.
	 * 5. Ticks UIManager layout, animations, and modals.
	 * 6. Calls process(delta) on all registered ProcessScript instances.
	 *    Queued network messages leave afterwards.
	 * 7. Recomputes the matrix of every object whose transform changed.
	 * 8. Renders the active scene and overlays UI via the graphics pipeline.
	 * 9. Ticks input, presents the frame, and polls platform window events.
	 */
	void tick();

	/**
	 * Recursively traverses a scene hierarchy to resolve dirty transforms.
	 *
	 * Any WorldObject with a dirty transform (needsMatrixUpdate() == true)
	 * has its world-space transformation matrix recalculated before rendering.
	 * tick() does this for every live object already, at O(changed objects);
	 * call this only to refresh a subtree outside the main loop.
	 *
	 * @param scene The root or sub-scene to process.
	 * @param delta Elapsed time since the previous frame in seconds.
	 */
	void processScene(Scene* scene, float delta);

	/**
	 * Registers a script to receive per-frame process(delta) callbacks.
	 * Called automatically by ProcessScriptComponent::_init().
	 */
	void addProcessableScript(ProcessScriptComponent* script);

	/**
	 * Unregisters a script from per-frame updates.
	 * Called automatically by ProcessScriptComponent::_deinit().
	 */
	void removeProcessableScript(ProcessScriptComponent* script);

	void setCamera(Camera* camera);
	Camera* getCamera();

	/** @return The renderer, or nullptr when headless; likewise the camera and UI. */
	GraphicsPipeline* getGraphicsPipeline();
	/**
	 * Name of the graphics API that draws the game, to show to people:
	 * "OpenGL", "Vulkan" or "Metal", or "headless". Valid after start().
	 */
	std::string getRendererName() const;
	/**
	 * Renderer counters of the last completed frame plus its duration:
	 * draw calls, triangles, culled and hidden meshes, shadow casters.
	 */
	FrameStats getFrameStats() const;
	UIManager* getUIManager();
	/** Engine-wide audio subsystem (2D/3D playback and mixing buses). */
	AudioSystem* getAudioSystem();
	/** Returns the active root scene hierarchy owned by the application. */
	Scene* getRootScene() const { return m_scene; }

	/**
	 * Pauses or resumes game simulation (physics stepping, ProcessScript
	 * callbacks, and world animations). UI, editor callbacks, scene matrix
	 * updates, and rendering continue to run while paused.
	 * @param paused True to freeze simulation (Edit/Pause mode), false to run.
	 */
	void setSimulationPaused(bool paused) { m_simulationPaused = paused; }
	/** @return True when game simulation is currently paused. */
	bool isSimulationPaused() const { return m_simulationPaused; }

	/**
	 * Registers an optional per-frame editor callback invoked during tick()
	 * even when simulation is paused (after UI processing, before scene
	 * matrix resolution and rendering).
	 */
	BIRD_NO_EXPORT void setEditorTickCallback(
		std::function<void(float)> callback) {
		m_editorTickCallback = std::move(callback);
	}

	/** Global physics state; every scene's PhysicsWorld is stepped through it. */
	PhysicsServer* getPhysicsServer();
	/** The fixed-step clock driving physicsProcess() and physics steps. */
	FixedStepClock& getPhysicsClock();

	/**
	 * Draws every physics world's colliders as wireframes each frame (into
	 * GraphicsPipeline::getDebugDraw()), configured by getPhysicsDebugSettings().
	 */
	void setPhysicsDebugDraw(bool enabled) { m_physicsDebugDraw = enabled; }
	bool isPhysicsDebugDrawEnabled() const { return m_physicsDebugDraw; }
	PhysicsDebugSettings& getPhysicsDebugSettings() { return m_physicsDebugSettings; }

	/** Smooth rendering between physics steps (on by default). */
	void setPhysicsInterpolation(bool enabled) { m_physicsInterpolation = enabled; }
	bool isPhysicsInterpolationEnabled() const { return m_physicsInterpolation; }

	/** Global navigation state; every scene's NavWorld is stepped through it. */
	NavServer* getNavServer();

	/**
	 * Draws every navigation world's NavMesh polygons and active agent paths
	 * into GraphicsPipeline::getDebugDraw(), configured by getNavDebugSettings().
	 */
	void setNavDebugDraw(bool enabled) { m_navDebugDraw = enabled; }
	bool isNavDebugDrawEnabled() const { return m_navDebugDraw; }
	NavDebugSettings& getNavDebugSettings() { return m_navDebugSettings; }

   private:
	/** Propagates a window size change to the renderer, camera and UI. */
	void handleResize();

	bool shouldQuit() const;
	/** Sleeps until the next fixed step is due. */
	void waitForNextStep() const;
	/** Hosts or joins the session named by the configuration. */
	void openConfiguredSession();
	/** Time of the frame about to begin. @return Empty once a replay is over. */
	std::optional<double> beginFrame();

	_own<ApplicationConfig> m_config;
	std::atomic<bool> m_quitRequested{false};
	_own<GraphicsPipeline> m_graphicsPipeline;	// null when headless
	UIManager* m_uiManager = nullptr;				 // null when headless
	_own<NetworkSystem> m_networkSystem;
	_own<LocalPlaytest> m_playtest;
	_own<NetworkStatsPanel> m_networkStats;
	/** Dedicated servers only. */
	_own<ServerConsole> m_console;
	_own<PhysicsServer> m_physicsServer;
	_own<NavServer> m_navServer;
	FixedStepClock m_physicsClock;
	bool m_physicsDebugDraw = false;
	bool m_physicsInterpolation = true;
	bool m_simulationPaused = false;
	PhysicsDebugSettings m_physicsDebugSettings;
	bool m_navDebugDraw = false;
	NavDebugSettings m_navDebugSettings;
	Scene* m_scene = nullptr;
	std::function<void(float)> m_editorTickCallback;

	/** Tolerates scripts adding or removing scripts (their own included) mid-loop. */
	IterationSafeList<ProcessScriptComponent> m_processableScripts;
	double m_startTime = 0.0;
	/** False until the first frame of a recorded or replayed session. */
	bool m_recordedFrames = false;
	/** Difference between the clocks of this machine and the recorded one. */
	double m_replayOffset = 0.0;
	float m_lastDelta = 0.0f;

	double m_lastFrameTime = 0.0;	// platform::now() at the previous tick
	double m_fpsWindowStart = 0.0;	// start of the current FPS second
	uint32_t m_framesThisSecond = 0;
};

}  // namespace bird

#endif	// BIRD_APPLICATION_H
