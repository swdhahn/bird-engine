#ifndef BIRD_VK_FOLIAGE_RENDERER_H
#define BIRD_VK_FOLIAGE_RENDERER_H

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "../../foliage/FoliageFrame.h"
#include "../generic/FrustumCuller.h"
#include "../generic/ShadowPlanner.h"
#include "VKFoliageCuller.h"

namespace bird {
class FoliageSystem;
class ResourceManager;
struct ImpostorAtlas;
}  // namespace bird

namespace bird::vk {

/**
 * Draws FoliageSystems with instancing: uploads instance buffers, bakes or
 * loads impostors, updates the wind block and the trample map, and draws
 * every chunk, level and sub-mesh in the G-buffer and shadow passes.
 *
 * Chunks sharing prototype, level and band form a run, whose state is bound
 * once. In views of many instances a compute shader culls single instances
 * (VKFoliageCuller); in others each chunk is one instanced draw.
 */
class VKFoliageRenderer {
   public:
	VKFoliageRenderer(VKContext& context, ResourceManager& resources);

	/**
	 * Uploads what changed and decides what each view of the frame draws. Call
	 * once per frame, outside of rendering and with the globals bound.
	 * @param shadows Views that drawShadowView() will be asked for.
	 */
	void prepareFrame(VKCommands& commands, const std::vector<FoliageSystem*>& systems,
			const FoliageFrameInfo& frame, const WorldEnvironment& environment,
			const ShadowPlan& shadows, CullingStats& stats);

	/** Draws the camera's foliage in the G-buffer pass. */
	void drawGBuffer(VKCommands& commands) const;
	/** Draws foliage casters into the current shadow tile. */
	void drawShadowView(VKCommands& commands, size_t view) const;

	/** Frees a system's GPU resources (it is being destroyed). */
	void release(FoliageSystem* system);

   private:
	struct PrototypeGpu {
		std::unique_ptr<VKStorage> instances;
		/** Records the buffer has room for. */
		uint32_t capacity = 0;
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
		/** Vertex data of `offset`, for this frame. */
		VKSlice offsetStream;
	};
	/** Adjacent draws sharing prototype, level and band. */
	struct Run {
		const SystemGpu* system;
		const PrototypeGpu* entry;
		const FoliageDraw* draws;
		size_t drawCount;
		uint64_t instances;
		/** Index in m_culler, when the view is culled there. */
		size_t culled = 0;
	};
	/** What one camera or shadow view draws. */
	struct View {
		Matrix4 viewProjection{1.0f};
		bool shadow = false;
		bool gpuCulled = false;
		/** Chunks by system; the runs refer to them. */
		std::vector<std::vector<FoliageDraw>> draws;
		std::vector<Run> runs;
	};
	/** An atlas drawn by the GPU, on its way back to the CPU. */
	struct Bake {
		std::weak_ptr<FoliagePrototype> prototype;
		std::shared_ptr<ImpostorAtlas> atlas;
		/** File that will hold the atlas; may be empty. */
		std::string path;
		std::unique_ptr<VKStorage> albedo;
		std::unique_ptr<VKStorage> normal;
		/** VKFrames::number() of the frame that draws it. */
		uint64_t frame = 0;
	};

	void uploadInstances(FoliageSystem& system, uint32_t id, PrototypeGpu& entry);
	void syncSystem(VKCommands& commands, FoliageSystem& system, SystemGpu& gpu);
	void updateTrample(VKCommands& commands);
	/** @return True when the prototype's impostor can be drawn. */
	bool ensureImpostor(
			VKCommands& commands, const std::shared_ptr<FoliagePrototype>& prototype);
	void startBake(VKCommands& commands, const std::shared_ptr<FoliagePrototype>& prototype);
	/** Hands a bake to its prototype once the GPU is done with it. */
	void finishBake();
	/** Decides what a view draws. @param stats May be null. */
	void prepareView(View& view, const FoliageView& culling, const Matrix4& viewProjection,
			CullingStats* stats);
	void drawView(VKCommands& commands, const View& view, VKRenderState state) const;
	void drawRun(VKCommands& commands, const View& view, const Run& run,
			VKRenderState& state) const;
	/** Issues a run's draws for one of its meshes. */
	void submitRun(VKCommands& commands, const View& view, const Run& run,
			const VKShader& program, const Mesh& mesh, uint32_t meshIndex) const;
	const VKShader& program(const foliage::ShaderPaths& paths) const;

	VKContext& m_context;
	ResourceManager& m_resources;
	mutable std::map<foliage::ShaderPaths, std::shared_ptr<Shader>> m_programs;
	std::unordered_map<FoliageSystem*, SystemGpu> m_systems;
	std::shared_ptr<Mesh> m_impostorQuad;
	std::optional<Bake> m_bake;

	/** Records of new layers uploaded per frame: 512 KiB. */
	static constexpr uint32_t kUploadsPerFrame = 16384;
	static constexpr uint32_t kBufferGranularity = 4096;
	uint32_t m_uploadBudget = 0;

	/** Last frame's bends and this frame's, alternating. */
	std::array<std::unique_ptr<VKImage>, 2> m_trampleMaps;
	uint32_t m_trampleCurrent = 0;
	foliage::TrampleRegion m_trample;

	/** Views with fewer instances draw faster without the compute pass. */
	static constexpr uint64_t kMinimumGpuCulledInstances = 10000;
	VKFoliageCuller m_culler;
	FoliageFrameInfo m_frame;
	View m_cameraView;
	/** By index in ShadowPlan::views. */
	std::vector<View> m_shadowViews;
};

}  // namespace bird::vk

#endif	// BIRD_VK_FOLIAGE_RENDERER_H
