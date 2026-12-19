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

class GLShader;

/** Camera state foliage needs for one frame. */
struct FoliageFrameInfo {
	Matrix4 viewProjection{1.0f};
	Vector3 cameraPosition{0.0f};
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
 * issues one instanced draw per chunk, level and sub-mesh in the G-buffer
 * and shadow passes.
 *
 * Instance streams occupy attribute locations 7 to 10; their pointers are
 * rebased per chunk, since neither OpenGL 4.1 nor OpenGL ES 3.0 offers
 * base-instance draws. One vertex array per mesh serves every prototype.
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
		uint64_t uploadedRevision = 0;
		const FoliagePrototype* prototype = nullptr;
	};
	struct SystemGpu {
		std::vector<PrototypeGpu> prototypes;
		std::vector<FoliageDraw> cameraDraws;
		std::vector<bool> impostorReady;
	};
	struct VaoEntry {
		std::weak_ptr<Mesh> mesh;
		uint32_t vao = 0;
	};
	/**
	 * One state setup in a draw list: a batch of chunks sharing prototype,
	 * level and band, for one sub-mesh (or the impostor quad). Drawn with one
	 * glMultiDrawElementsIndirect when the context supports it, else one
	 * instanced draw per chunk with the state bound once.
	 */
	struct DrawJob {
		FoliageDrawBatch batch;
		/** Sub-mesh of the batch's level, or -1 for the impostor quad. */
		int32_t subMesh = -1;
		uint32_t indexCount = 0;
		/** First command of this job in m_commands. */
		uint32_t firstCommand = 0;
	};

	void syncSystem(FoliageSystem& system, SystemGpu& gpu);
	void uploadWind(const WorldEnvironment& environment, const FoliageFrameInfo& frame,
			const std::vector<FoliageSystem*>& systems);
	void updateTrample(const std::vector<FoliageSystem*>& systems, const FoliageFrameInfo& frame,
			GLRenderState& state);
	bool ensureImpostor(FoliagePrototype& prototype, GLRenderState& state);
	void bakeImpostor(FoliagePrototype& prototype, GLRenderState& state);
	uint32_t vaoFor(const std::shared_ptr<Mesh>& mesh);
	void bindInstanceStream(uint32_t vbo, uint32_t firstInstance);
	GLShader& colorProgram(const FoliagePrototype& prototype, Material* material);
	GLShader& shadowProgram(const FoliagePrototype& prototype, Material* material);
	GLShader& program(const std::string& vertex, const std::string& fragment);
	void drawList(FoliageSystem& system, SystemGpu& gpu, const std::vector<FoliageDraw>& draws,
			const Matrix4& viewProjection, bool shadow, GLRenderState& state);
	void planJobs(SystemGpu& gpu, const std::vector<FoliageDrawBatch>& batches, bool indirect);
	void drawJob(const PrototypeGpu& entry, const DrawJob& job, bool indirect);
	void uploadCommands();
	void ensureTrampleTargets();
	void bindTrampleForSampling();

	ResourceManager& m_resources;
	std::unordered_map<FoliageSystem*, SystemGpu> m_systems;
	std::unordered_map<const Mesh*, VaoEntry> m_vaos;
	std::map<std::pair<std::string, std::string>, std::shared_ptr<Shader>> m_programs;
	std::unique_ptr<Buffer<WindUBOData>> m_windBlock;
	std::shared_ptr<Mesh> m_impostorQuad;
	uint32_t m_impostorBakesThisFrame = 0;

	// Trample map: two RGBA8 targets, ping-ponged.
	uint32_t m_trampleTextures[2] = {0, 0};
	uint32_t m_trampleFramebuffers[2] = {0, 0};
	uint32_t m_trampleDummy = 0;
	uint32_t m_trampleCurrent = 0;
	bool m_trampleActive = false;
	bool m_trampleValid = false;
	Vector2 m_trampleMin{0.0f};
	float m_trampleExtent = 64.0f;

	FoliageFrameInfo m_frame;
	std::vector<FoliageDraw> m_scratch;
	// Draw-list batching: reordered draws, their jobs, and indirect commands.
	std::vector<FoliageDraw> m_batched;
	std::vector<DrawJob> m_jobs;
	std::vector<IndirectDrawCommand> m_commands;
	uint32_t m_indirectBuffer = 0;
	/** Bytes allocated for m_indirectBuffer. */
	size_t m_indirectCapacity = 0;
	/** Bytes of m_indirectBuffer already used this frame. */
	size_t m_indirectCursor = 0;
	/** Byte offset of the current draw list's commands. */
	size_t m_indirectListBase = 0;
};

}  // namespace bird::gl

#endif	// BIRD_GL_FOLIAGE_RENDERER_H
