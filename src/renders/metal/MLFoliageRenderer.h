#ifndef BIRD_ML_FOLIAGE_RENDERER_H
#define BIRD_ML_FOLIAGE_RENDERER_H

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../foliage/FoliageCulling.h"
#include "../generic/Buffer.h"
#include "../generic/FrustumCuller.h"
#include "../generic/ShadowPlanner.h"
#include "MLFoliageCuller.h"
#include "MLRenderEncoder.h"

namespace bird {
class FoliageSystem;
class Material;
class ResourceManager;
struct ImpostorAtlas;
struct WorldEnvironment;
}  // namespace bird

namespace bird::metal {

/** Camera state foliage needs for one frame. */
struct FoliageFrameInfo {
	Matrix4 viewProjection{1.0f};
	/** Relative to renderOrigin, like every coordinate here. */
	Vector3 cameraPosition{0.0f};
	WorldVector3 renderOrigin{0.0};
	/** 1 / tan(vertical field of view / 2). */
	float projectionScale = 1.0f;
	Frustum frustum;
	float deltaSeconds = 0.0f;
};

/**
 * Draws FoliageSystems with instancing: uploads instance buffers, bakes or
 * loads impostors, updates the wind block and the trample map, and draws
 * every chunk, level and sub-mesh in the G-buffer and shadow passes.
 *
 * prepareFrame() does everything that needs passes of its own, for the
 * camera and all shadow views, so the draws interrupt no render pass. Chunks
 * sharing prototype, level and band form a run, whose state is bound once.
 * In views of many instances a compute shader culls single instances and one
 * indirect draw shows those left; smaller views draw one range per chunk.
 */
class MLFoliageRenderer {
   public:
	explicit MLFoliageRenderer(ResourceManager& resources);
	~MLFoliageRenderer();
	MLFoliageRenderer(const MLFoliageRenderer&) = delete;
	MLFoliageRenderer& operator=(const MLFoliageRenderer&) = delete;

	/**
	 * Uploads changed instances, bakes at most one impostor, fills the wind
	 * block, advances the trample map and culls every view.
	 * @param shadowViews Views drawShadowView() will be called for.
	 */
	void prepareFrame(const std::vector<FoliageSystem*>& systems, const FoliageFrameInfo& frame,
			const std::vector<ShadowView>& shadowViews, const WorldEnvironment& environment,
			CullingStats& stats);

	/** Draws the camera's foliage into the G-buffer. */
	void drawGBuffer(MLRenderEncoder& encoder);
	/** Draws foliage casters into the current shadow tile. */
	void drawShadowView(size_t view, MLRenderEncoder& encoder);

	/** Frees a system's GPU resources (it is being destroyed). */
	void release(FoliageSystem* system);

   private:
	struct PrototypeGpu {
		id<MTLBuffer> instances = nil;
		/** FoliageSystem::layerIdentity of the uploaded contents. */
		uint64_t layer = 0;
		const FoliagePrototype* prototype = nullptr;
		/** False while a new layer uploads, a part per frame; it is not drawn. */
		bool ready = false;
	};
	struct SystemGpu {
		std::vector<PrototypeGpu> prototypes;
		std::vector<bool> impostorReady;
		/** The system's origin relative to the render origin. */
		Vector3 offset{0.0f};
	};
	/** Adjacent draws sharing prototype, level and band. */
	struct Run {
		const SystemGpu* system;
		const PrototypeGpu* entry;
		/** Range in View::draws. */
		size_t firstDraw;
		size_t drawCount;
		FoliageCullOutput culled;
	};
	/** The camera, or one shadow view. */
	struct View {
		Matrix4 viewProjection{1.0f};
		Frustum frustum;
		bool shadow = false;
		std::vector<FoliageDraw> draws;
		std::vector<Run> runs;
		uint64_t instances = 0;
		/** Whether m_culler wrote the draws of this view. */
		bool gpuCulled = false;
	};

	void syncSystem(FoliageSystem& system, SystemGpu& gpu);
	void uploadInstances(FoliageSystem& system, uint32_t id, PrototypeGpu& entry);
	/** Gives an entry a buffer for at least `records` instances. */
	void acquireBuffer(PrototypeGpu& entry, uint32_t records);
	/** Takes an entry's buffer back for reuse. */
	void recycleBuffer(PrototypeGpu& entry);

	void updateTrampleRegion(const FoliageSystem* trampler);
	void renderTrample(const FoliageSystem& trampler);
	void uploadWind(const WorldEnvironment& environment);

	bool ensureImpostor(FoliagePrototype& prototype);
	std::shared_ptr<ImpostorAtlas> bakeImpostor(FoliagePrototype& prototype);

	/** Collects a view's draws of the given systems. */
	void collect(const std::vector<FoliageSystem*>& systems, View& view, CullingStats* stats);
	void addCullRuns(View& view);
	void drawView(const View& view, MLRenderEncoder& encoder);
	void drawRun(const View& view, const Run& run, FoliagePushConstants& push,
			MLRenderEncoder& encoder);
	/** Issues a run's draws for one of its meshes. */
	void submitRun(const View& view, const Run& run, const Mesh& mesh, uint32_t subMesh,
			MLRenderEncoder& encoder);
	MLShader& program(const std::string& vertex, const std::string& fragment);
	MLShader& meshProgram(const FoliagePrototype& prototype, Material* material, bool shadow);

	/** Records of new layers uploaded per frame: 512 KiB. */
	static constexpr uint32_t kUploadsPerFrame = 16384;
	static constexpr size_t kMaxFreeBuffers = 16;
	static constexpr uint32_t kBufferGranularity = 4096;
	/** Views with fewer instances draw faster without the compute pass. */
	static constexpr uint64_t kMinimumGpuCulledInstances = 10000;

	ResourceManager& m_resources;
	std::unordered_map<FoliageSystem*, SystemGpu> m_systems;
	std::map<std::pair<std::string, std::string>, std::shared_ptr<Shader>> m_programs;
	std::unique_ptr<Buffer<WindUBOData>> m_windBlock;
	std::shared_ptr<Mesh> m_impostorQuad;
	MLFoliageCuller m_culler;
	uint32_t m_uploadBudget = 0;
	bool m_impostorBaked = false;
	std::vector<id<MTLBuffer>> m_freeBuffers;

	FoliageFrameInfo m_frame;
	View m_cameraView;
	std::vector<View> m_shadowViews;
	std::vector<FoliageDraw> m_drawScratch;

	/** Trample map: the current state and the one before, alternating. */
	std::array<std::shared_ptr<Texture>, 2> m_trample;
	/** Sampled while the trample map is off: untouched ground. */
	std::shared_ptr<Texture> m_untrampled;
	uint32_t m_trampleCurrent = 0;
	bool m_trampleActive = false;
	bool m_trampleValid = false;
	Vector2 m_trampleMin{0.0f};
	/** The region's corner last frame, in this frame's coordinates. */
	Vector2 m_tramplePreviousMin{0.0f};
	/** Render origin m_trampleMin is relative to. */
	WorldVector3 m_trampleOrigin{0.0};
	float m_trampleExtent = 64.0f;
};

}  // namespace bird::metal

#endif	// BIRD_ML_FOLIAGE_RENDERER_H
