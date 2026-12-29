//
// Created by Seth Hahn on 11/6/22.
//

#ifndef BIRD_GRAPHICSPIPELINE_H
#define BIRD_GRAPHICSPIPELINE_H

#include <memory>
#include <string>
#include <vector>

#include "../scene/Camera.h"
#include "../scene/DefaultCamera.h"
#include "../scene/Scene.h"
#include "../scene/components/LightComponent.h"
#include "../scene/components/MeshComponent.h"
#include "../scene/components/ParticleEmitter.h"
#include "DebugDraw.h"
#include "Window.h"
#include "generic/Buffer.h"
#include "generic/Fog.h"
#include "generic/FogFrame.h"
#include "generic/FrameBuffer.h"
#include "generic/FrameStats.h"
#include "generic/FrustumCuller.h"
#include "generic/GpuLayouts.h"
#include "generic/LightList.h"
#include "generic/RenderQueue.h"
#include "generic/RenderScale.h"
#include "generic/ShadowPlanner.h"

namespace bird {

class FogVolumeComponent;
class TerrainHorizonMap;
class FoliageSystem;
struct FoliageFrameInfo;

/** What a backend knows of a frame before it draws the world. */
struct WorldFrame {
	/** Size of the world's targets, which may differ from the window's. */
	uint32_t targetWidth = 1;
	uint32_t targetHeight = 1;
	GlobalUBOData globals{};
	Matrix4 viewProjection{1.0f};
	/** Relative to the render origin, like every coordinate here. */
	Vector3 cameraPosition{0.0f};
	Frustum frustum;
	std::vector<LightSnapshot> lights;
	/** Lights that forward-shaded materials evaluate. */
	LightsUBOData forwardLights{};
	ShadowPlan shadows;
};

/**
 * Abstract graphics backend abstraction.
 *
 * Implements rendering orchestration across OpenGL, Vulkan, Metal, and DirectX.
 * Owns the application window, active camera, standard global/material uniform
 * buffers, orthographic UI projection, and active mesh component registries.
 */
class GraphicsPipeline {
   public:
	/**
	 * @param graphicsPipeline Type identifier of this backend implementation.
	 */
	GraphicsPipeline(GraphicsPipelineType graphicsPipeline);
	virtual ~GraphicsPipeline();

	/** Initializes graphic API contexts, windowing, buffers, and pipeline shaders. */
	virtual void init() = 0;

	/** Tears down graphics contexts and frees GPU resources. */
	virtual void cleanUp() = 0;

	/** Prepares common engine buffers and default mesh primitives. */
	void initializeGraphicSpecifics();

	/**
	 * Renders an entire scene hierarchy, executes post-processing, and blits UI.
	 * @param scene Active root scene node to render.
	 */
	virtual void renderRootScene(Scene* scene) = 0;

	/** Shows the frame that renderRootScene() drew. */
	virtual void present();

	/** Returns human-readable backend name (e.g. "OpenGL", "Vulkan"). */
	virtual std::string getName() const = 0;

	std::unique_ptr<Window>& getWindow();

	/**
	 * Adapts every size-dependent resource to a new window size.
	 *
	 * Rebuilds post-process framebuffers and updates orthographic projection.
	 * @param framebufferWidth Render target width in physical pixels.
	 * @param framebufferHeight Render target height in physical pixels.
	 * @param uiWidth Window coordinate width for UI projection.
	 * @param uiHeight Window coordinate height for UI projection.
	 */
	virtual void resize(uint32_t framebufferWidth, uint32_t framebufferHeight,
						uint32_t uiWidth, uint32_t uiHeight);

	void setCamera(Camera* camera);
	Camera* getCamera();

	/** Registers an active mesh component to be drawn during scene rendering. */
	void addMesh(MeshComponent* mesh);

	/** Removes an active mesh component from the drawing list. */
	void removeMesh(MeshComponent* mesh);

	/**
	 * Removes a mesh's proxy from its partition, keeping the mesh registered.
	 * Scene::setSpatialPartitionSettings calls this before replacing a
	 * partition, then _requeueSpatialProxy() once the new one exists.
	 */
	void _detachSpatialProxy(MeshComponent* mesh);

	/** Schedules a registered mesh for (re)insertion into its scene's partition. */
	void _requeueSpatialProxy(MeshComponent* mesh);

	/** Recomputes a registered mesh's bounds before the next frame draws. */
	void _refreshMesh(MeshComponent* mesh);

	/** Registers an active light to illuminate the scene. */
	void addLight(LightComponent* light);

	/** Removes an active light. */
	void removeLight(LightComponent* light);

	/** Registers an active particle emitter to be drawn in the forward pass. */
	void addParticleEmitter(ParticleEmitter* emitter);

	/** Removes an active particle emitter from the drawing list. */
	void removeParticleEmitter(ParticleEmitter* emitter);

	/** Registers a local fog volume (FogVolumeComponent::init). */
	void addFogVolume(FogVolumeComponent* volume);

	/** Unregisters a local fog volume. */
	void removeFogVolume(FogVolumeComponent* volume);

	/** Registers a foliage system drawn with the scene (FoliageSystem::init). */
	void addFoliageSystem(FoliageSystem* foliage);

	/** Unregisters a foliage system and frees its GPU resources. */
	void removeFoliageSystem(FoliageSystem* foliage);

	/**
	 * Horizons of the streamed terrain, which shade hills and valleys
	 * (StreamedWorld::init); null for none. One world's at a time.
	 */
	void setTerrainHorizonMap(std::shared_ptr<TerrainHorizonMap> horizons) {
		m_terrainHorizons = std::move(horizons);
	}
	const std::shared_ptr<TerrainHorizonMap>& getTerrainHorizonMap() const {
		return m_terrainHorizons;
	}

	/**
	 * Fills plan's terrain-horizon block from the world environment, when a
	 * horizon map is set and the camera's environment wants terrain shadows
	 * or occlusion. The caller must then bind getTerrainHorizonMap()'s
	 * texture at SAMPLER_BINDING_TERRAIN_HORIZON; without it the block stays
	 * zero, which shaders read as "no terrain horizons".
	 * @return Whether the texture must be bound.
	 */
	bool applyTerrainHorizons(ShadowPlan& plan) const;

	/** Registered foliage systems. */
	const std::vector<FoliageSystem*>& getFoliageSystems() const { return m_foliageSystems; }

	/**
	 * World-space debug lines drawn over this frame's 3D scene. The
	 * Application clears the list at the start of each frame.
	 */
	DebugDrawList& getDebugDraw() { return m_debugDraw; }
	/** World position the coordinates sent to the GPU are relative to. */
	BIRD_NO_EXPORT const WorldVector3& getRenderOrigin() const {
		return m_renderOrigin;
	}

	/**
	 * Returns the per-frame frustum culling statistics (culled vs. rendered
	 * counts broken down by deferred, forward opaque, transparent, and
	 * particle emitters) collected during the most recent frame.
	 */
	const CullingStats& getCullingStats() const {
		return m_frustumCuller.getStats();
	}

	/**
	 * Enables or disables frustum culling for meshes and particle emitters.
	 * Disabling culling is useful for debugging bounds or profiling culling
	 * savings.
	 * @param enabled True to cull off-screen renderables (default).
	 */
	void setFrustumCullingEnabled(bool enabled) {
		m_frustumCuller.setEnabled(enabled);
	}

	/** @return True when frustum culling is enabled. */
	bool isFrustumCullingEnabled() const {
		return m_frustumCuller.isEnabled();
	}

	/** Shared full-screen quad mesh used for post-processing passes. */
	static std::shared_ptr<Mesh> s_quad_mesh;

	/**
	 * Counters of the most recently completed frame (draw calls,
	 * triangles, culling, shadows, lights). frameMilliseconds is filled
	 * in by Application::getFrameStats.
	 */
	const FrameStats& getFrameStats() const { return m_lastFrameStats; }

	/**
	 * Advances the clock shaders read (GlobalUBOData::timeParams).
	 * @param seconds Real time since start; wrapped hourly for precision.
	 * @param delta Seconds since the previous frame.
	 */
	void setFrameTime(double seconds, float delta);
	/** Seconds that shaders read, wrapped hourly (timeParams.x). */
	double getShaderTime() const;

   protected:
	/** Backends free a removed foliage system's GPU resources here. */
	virtual void onFoliageSystemRemoved(FoliageSystem* foliage) { (void)foliage; }

	/** Frees what initializeGraphicSpecifics() created; call before the device goes. */
	void releaseGraphicSpecifics();

	/** Copies this frame's counters into the published snapshot. */
	void publishFrameStats();

	/** Packs camera, screen, and environment constants for this frame. */
	GlobalUBOData buildGlobalData() const;
	/**
	 * Size the active camera's WorldEnvironment::renderScale or renderHeight
	 * asks of the world's targets.
	 * @param maxSize Largest width or height the backend can draw to.
	 */
	render_scale::TargetSize worldTargetSize(uint32_t maxSize) const;
	/**
	 * Does the work on the CPU that precedes drawing the world: moves the
	 * render origin, culls into m_renderQueue, plans shadows and gathers
	 * m_shadowCasters. Call once per frame.
	 */
	WorldFrame prepareWorldFrame(
			uint32_t targetWidth, uint32_t targetHeight, const ShadowSettings& shadowSettings);
	/** The part of a frame that fog needs. */
	FogFrameInfo fogFrameInfo(const WorldFrame& frame) const;
	/** The part of a frame that foliage needs. */
	FoliageFrameInfo foliageFrameInfo(const WorldFrame& frame) const;
	/** Follows the camera with the render origin. Call once, before a frame draws. */
	void updateRenderOrigin();

	/**
	 * Rebuilds m_renderQueue from the meshes the spatial partitions return
	 * for the camera frustum: culls each sub-mesh, buckets by material, and
	 * sorts. O(c + k) for c partition cells visited and k meshes returned,
	 * plus the dynamic meshes whose bounds are refreshed.
	 * @param frustum Camera frustum.
	 */
	void buildRenderQueue(const Frustum& frustum);

	/**
	 * Fills m_shadowCasters with one draw list per shadow view, each built
	 * from a partition query with that view's frustum.
	 */
	void gatherShadowCasters(const ShadowPlan& plan);

	/**
	 * Brings partition proxies up to date: new meshes, static meshes that
	 * moved, and every dynamic mesh whose transform or geometry changed.
	 * O(new + moved static + dynamic); a frame on which some existing mesh's
	 * geometry was edited checks every registered mesh.
	 */
	void refreshSpatialProxies();
	/** Updates one mesh's proxy, inserting it when it has none. */
	void refreshSpatialProxy(MeshComponent* component, bool force);

	/** Appends the registered meshes whose proxies may intersect a frustum. */
	SpatialQueryStats queryMeshes(const Frustum& frustum, std::vector<MeshComponent*>& out);

	/** Captures every registered light's world-space state. */
	std::vector<LightSnapshot> snapshotLights();
	/** Captures every visible fog volume's world-space state. */
	std::vector<fog::VolumeSnapshot> snapshotFogVolumes();

	std::unique_ptr<Window> m_pWindow = nullptr;
	Camera* m_camera;
	WorldVector3 m_renderOrigin{0.0};
	Matrix4 m_orthoMatrix;
	DefaultCamera* m_defaultCamera;
	std::unique_ptr<Buffer<GlobalUBOData>> m_globalUBO;

	std::vector<MeshComponent*> m_meshes;
	std::vector<LightComponent*> m_lights;
	std::vector<ParticleEmitter*> m_particleEmitters;
	std::vector<ParticleEmitter*> m_visibleParticleEmitters;
	std::vector<FogVolumeComponent*> m_fogVolumes;
	std::vector<FoliageSystem*> m_foliageSystems;
	std::shared_ptr<TerrainHorizonMap> m_terrainHorizons;
	FrustumCuller m_frustumCuller;
	RenderQueue m_renderQueue;
	/** Caster draws per shadow view, aligned with ShadowPlan::views. */
	std::vector<std::vector<RenderItem>> m_shadowCasters;
	/** Meshes whose bounds are checked every frame (not static, or skinned). */
	std::vector<MeshComponent*> m_dynamicMeshes;
	/** Meshes awaiting insertion into a partition. */
	std::vector<MeshComponent*> m_pendingSpatial;
	/** Meshes whose object belongs to no scene; tested individually. */
	std::vector<MeshComponent*> m_unpartitionedMeshes;
	/** Partitions holding at least one registered mesh, with their mesh counts. */
	std::vector<std::pair<SpatialPartition*, uint32_t>> m_partitionUse;
	uint64_t m_seenBoundsEpoch = ~0ull;
	std::vector<MeshComponent*> m_refreshScratch;
	std::vector<void*> m_queryScratch;
	std::vector<MeshComponent*> m_visibleScratch;
	std::vector<std::unique_ptr<FrameBuffer>> m_framebuffers;
	DebugDrawList m_debugDraw;
	FrameStats m_lastFrameStats;
	/** Meshes skipped this frame because their object is hidden. */
	uint32_t m_hiddenMeshes = 0;
	/** Lights evaluated in the last frame (for FrameStats). */
	uint32_t m_lastLightCount = 0;
	double m_shaderTime = 0.0;
	float m_shaderDelta = 0.0f;
	uint64_t m_shaderFrame = 0;
};

}  // namespace bird

#endif	// BIRD_GRAPHICSPIPELINE_H
