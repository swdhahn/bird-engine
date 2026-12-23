#ifndef BIRD_GL_FOLIAGE_RENDERER_H
#define BIRD_GL_FOLIAGE_RENDERER_H

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "../../foliage/FoliageCulling.h"
#include "../generic/Buffer.h"
#include "../generic/FrustumCuller.h"
#include "../generic/GpuLayouts.h"
#include "../generic/ShadowPlanner.h"
#include "GLRenderState.h"

namespace bird {
class FoliageSystem;
class FoliagePrototype;
class Material;
class Mesh;
class ResourceManager;
class Shader;
class WorldEnvironment;
}  // namespace bird

namespace bird::gl {

class GLFoliageCuller;
class GLShader;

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
	uint32_t windowWidth = 1;
	uint32_t windowHeight = 1;
};

/**
 * Draws FoliageSystems with instancing: uploads instance buffers, bakes
 * or loads impostors, updates the wind block and the trample map, and
 * draws every chunk, level and sub-mesh in the G-buffer and shadow passes.
 *
 * Chunks sharing prototype, level and band form a run, whose state is bound
 * once. A run is drawn in the best way the context offers:
 * - OpenGL 4.6, in views of many instances: a compute shader culls single
 *   instances and one indirect draw shows those left (GLFoliageCuller);
 * - GLCapabilities::multiDrawIndirect: one multi-draw for all its chunks;
 * - otherwise (OpenGL 4.1, OpenGL ES 3.0): one instanced draw per chunk,
 *   rebasing the instance stream, since base instances are unavailable.
 *
 * Instance streams occupy attribute locations 7 to 10. One vertex array per
 * mesh serves every prototype.
 */
class GLFoliageRenderer {
   public:
	explicit GLFoliageRenderer(ResourceManager& resources);
	~GLFoliageRenderer();
	GLFoliageRenderer(const GLFoliageRenderer&) = delete;
	GLFoliageRenderer& operator=(const GLFoliageRenderer&) = delete;

	/**
	 * Per-frame preparation, before the shadow pass: uploads changed
	 * instance buffers, bakes at most one impostor, fills the wind block,
	 * advances the trample map and culls every system for the camera.
	 * Leaves the default framebuffer bound.
	 */
	void prepareFrame(const std::vector<FoliageSystem*>& systems, const FoliageFrameInfo& frame,
			const WorldEnvironment& environment, GLRenderState& state, CullingStats& stats);

	/** Draws the camera's foliage into the bound G-buffer. */
	void drawGBuffer(GLRenderState& state);

	/** Culls and draws foliage casters into the bound shadow tile. */
	void drawShadowView(const ShadowView& view, GLRenderState& state);

	/** Frees a system's GPU resources (it is being destroyed). */
	void release(FoliageSystem* system);

   private:
	struct PrototypeGpu {
		uint32_t vbo = 0;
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
		std::vector<FoliageDraw> cameraDraws;
		std::vector<FoliageDraw> shadowDraws;
		std::vector<bool> impostorReady;
		/** The system's origin relative to the render origin. */
		Vector3 offset{0.0f};
	};
	/** Adjacent draws sharing prototype, level and band. */
	struct Run {
		const SystemGpu* system;
		const PrototypeGpu* entry;
		const FoliageDraw* draws;
		size_t drawCount;
		/** First of the run's commands in m_commands: every draw of mesh 0, then of mesh 1. */
		size_t firstCommand = 0;
	};
	struct VaoEntry {
		std::weak_ptr<Mesh> mesh;
		uint32_t vao = 0;
	};

	void syncSystem(FoliageSystem& system, SystemGpu& gpu);
	void uploadWind(const WorldEnvironment& environment, const FoliageFrameInfo& frame,
			const std::vector<FoliageSystem*>& systems);
	void updateTrample(const std::vector<FoliageSystem*>& systems, const FoliageFrameInfo& frame,
			GLRenderState& state);
	bool ensureImpostor(FoliagePrototype& prototype, GLRenderState& state);
	void bakeImpostor(FoliagePrototype& prototype, GLRenderState& state);
	uint32_t vaoFor(const std::shared_ptr<Mesh>& mesh);
	/** Points the instance attributes at a record of the bound array buffer. */
	void setInstanceStream(uint32_t firstInstance);
	/** Appends the batches of a draw list to m_runs, which refer to the list. */
	void collectRuns(SystemGpu& gpu, std::vector<FoliageDraw>& draws);
	/** Writes and uploads the indirect commands of m_runs. */
	void uploadCommands();
	/** Culls the instances of m_runs on the GPU. */
	void cullRuns(const Frustum& frustum);
	/** Culls (where the GPU can) and draws m_runs, then clears them. */
	void drawRuns(const Matrix4& viewProjection, const Frustum& frustum, bool shadow,
			GLRenderState& state);
	void drawRun(size_t index, FoliagePushConstants& push, bool shadow, GLRenderState& state);
	/** Issues a run's draws for one of its meshes. */
	void submitRun(
			size_t index, const std::shared_ptr<Mesh>& mesh, uint32_t subMesh, uint32_t indices);
	/** Gives an entry a buffer for at least `records` instances. */
	void acquireBuffer(PrototypeGpu& entry, uint32_t records);
	/** Takes an entry's buffer back for reuse. */
	void recycleBuffer(PrototypeGpu& entry);
	void uploadInstances(FoliageSystem& system, uint32_t id, PrototypeGpu& entry);
	GLShader& colorProgram(const FoliagePrototype& prototype, Material* material);
	GLShader& shadowProgram(const FoliagePrototype& prototype, Material* material);
	GLShader& program(const std::string& vertex, const std::string& fragment);
	void ensureTrampleTargets();
	void bindTrampleForSampling();

	ResourceManager& m_resources;
	std::unordered_map<FoliageSystem*, SystemGpu> m_systems;
	std::unordered_map<const Mesh*, VaoEntry> m_vaos;
	std::map<std::pair<std::string, std::string>, std::shared_ptr<Shader>> m_programs;
	std::unique_ptr<Buffer<WindUBOData>> m_windBlock;
	std::shared_ptr<Mesh> m_impostorQuad;
	uint32_t m_impostorBakesThisFrame = 0;
	/** Records of new layers uploaded per frame: 512 KiB. */
	static constexpr uint32_t kUploadsPerFrame = 16384;
	uint32_t m_uploadBudget = 0;
	struct FreeBuffer {
		uint32_t vbo;
		uint32_t capacity;
	};
	static constexpr size_t kMaxFreeBuffers = 16;
	static constexpr uint32_t kBufferGranularity = 4096;
	std::vector<FreeBuffer> m_freeBuffers;

	// Trample map: two RGBA8 targets, ping-ponged.
	uint32_t m_trampleTextures[2] = {0, 0};
	uint32_t m_trampleFramebuffers[2] = {0, 0};
	uint32_t m_trampleDummy = 0;
	uint32_t m_trampleCurrent = 0;
	bool m_trampleActive = false;
	bool m_trampleValid = false;
	Vector2 m_trampleMin{0.0f};
	/** Render origin m_trampleMin is relative to. */
	WorldVector3 m_trampleOrigin{0.0};
	float m_trampleExtent = 64.0f;

	FoliageFrameInfo m_frame;
	std::vector<Run> m_runs;
	/** Null where the context lacks GLCapabilities::gpuCulling. */
	std::unique_ptr<GLFoliageCuller> m_culler;
	/** Views with fewer instances draw faster without the compute pass. */
	static constexpr uint64_t kMinimumGpuCulledInstances = 10000;
	/** Whether m_culler handles the view being drawn. */
	bool m_gpuCulledView = false;
	/** Commands of the view being drawn, where multi-draw indirect replaces chunk draws. */
	std::vector<IndirectDrawCommand> m_commands;
	uint32_t m_indirectBuffer = 0;
	/** Bytes allocated for m_indirectBuffer. */
	size_t m_indirectCapacity = 0;
	/** Bytes of m_indirectBuffer already used this frame. */
	size_t m_indirectCursor = 0;
	/** Byte offset of m_commands in m_indirectBuffer. */
	size_t m_indirectListBase = 0;
};

}  // namespace bird::gl

#endif	// BIRD_GL_FOLIAGE_RENDERER_H
