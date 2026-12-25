#ifndef BIRD_ML_RENDER_ENCODER_H
#define BIRD_ML_RENDER_ENCODER_H

#include <array>
#include <cstdint>

#include "../../util/Math.h"
#include "MLApi.h"
#include "MLContext.h"
#include "MLMesh.h"
#include "MLShader.h"
#include "MLTexture.h"

namespace bird::metal {

/** Faces discarded by the rasterizer. */
enum class MLCull : uint8_t { None, Back, Front };

/** Depth comparison functions used by the passes. */
enum class MLDepthFunc : uint8_t { Less, LessEqual, Greater, Always };

/** Collects the attachments of a render pass. */
class MLPassBuilder {
   public:
	/** Adds the next color target. */
	MLPassBuilder& color(id<MTLTexture> texture, MTLLoadAction load,
			MTLClearColor clear = MTLClearColorMake(0, 0, 0, 0));
	/** Leaves the next color target out, for shaders that write past it. */
	MLPassBuilder& skip();
	/** Selects a mipmap level and a cube face of the target added last. */
	MLPassBuilder& face(uint32_t level, uint32_t face);
	/** Selects a slice of the 3D target added last. */
	MLPassBuilder& plane(uint32_t plane);
	/**
	 * Sets the depth target, cleared to 1 when `load` says so.
	 * @param store DontCare when no later pass reads it.
	 */
	MLPassBuilder& depth(id<MTLTexture> texture, MTLLoadAction load,
			MTLStoreAction store = MTLStoreActionStore);

	MTLRenderPassDescriptor* descriptor() const { return m_pass; }

   private:
	MTLRenderPassDescriptor* m_pass = [MTLRenderPassDescriptor renderPassDescriptor];
	uint32_t m_colors = 0;
};

/**
 * One render pass being recorded; the destructor ends it. Only one may exist
 * at a time.
 *
 * Draws use the blocks and textures of MLContext::bindings(). State set
 * redundantly costs nothing: the encoder forwards only what changed and what
 * the program reads. A new pass starts without depth testing, blending and
 * culling, its viewport and scissor covering the whole target.
 */
class MLRenderEncoder {
   public:
	MLRenderEncoder(const MLPassBuilder& pass, const char* name);
	~MLRenderEncoder();
	MLRenderEncoder(const MLRenderEncoder&) = delete;
	MLRenderEncoder& operator=(const MLRenderEncoder&) = delete;

	/** Restricts drawing to a rectangle; y counts from the bottom, as in OpenGL. */
	void setViewport(uint32_t x, uint32_t y, uint32_t width, uint32_t height);
	void setBlend(MLBlend blend);
	void setCull(MLCull cull);
	/** Compares and writes depth. */
	void setDepth(MLDepthFunc func, bool write);
	/** Neither compares nor writes depth. */
	void disableDepth() { setDepth(MLDepthFunc::Always, false); }
	/** Clamps geometry beyond the near and far planes instead of clipping it. */
	void setDepthClamp(bool enabled);
	/** Constant and slope-scaled depth offset; zeros turn it off. */
	void setDepthBias(float constant, float slope);

	/**
	 * @param opaque Promises that the next draws discard no fragment, whatever
	 *        the program could do. The GPU then skips fragments that later
	 *        draws hide, which it cannot do for a program that may discard.
	 */
	void setProgram(MLShader& program, bool opaque = false);
	MLShader& program() { return *m_program; }

	/** Makes every location read (0, 0, 0, 1) until set again. */
	void clearStreams();
	void setStream(uint32_t location, const MLSlice& data, const MLVertexStream& stream);
	/** Gives a location one value for all vertices. */
	void setConstant(uint32_t location, const Vector4& value);

	/** Draws a whole mesh, counting it in the frame's statistics. */
	void draw(const MLMesh& mesh);
	/** Draws the shared full-screen quad. */
	void drawFullscreenQuad();
	void drawArrays(MTLPrimitiveType primitive, uint32_t count);
	/**
	 * Draws triangles from 32-bit indices.
	 * @param firstIndex Index of the first index.
	 * @param firstInstance Record that per-instance streams start at.
	 */
	void drawIndexed(uint32_t indexCount, const MLSlice& indices, uint32_t firstIndex = 0,
			uint32_t instances = 1, uint32_t firstInstance = 0);
	/** Draws what an IndirectDrawCommand in `arguments` says. */
	void drawIndexedIndirect(const MLSlice& indices, const MLSlice& arguments);

   private:
	/** What a stage has bound, to leave out repeated calls. */
	struct StageCache {
		std::array<MLSlice, slots::kUniformBlocks> uniforms;
		std::array<__unsafe_unretained id<MTLTexture>, slots::kTextures> textures{};
		std::array<__unsafe_unretained id<MTLSamplerState>, slots::kTextures> samplers{};
		uint64_t pushConstants = 0;
	};

	/** Brings the encoder up to date with the state of the next draw. */
	void prepare();
	void bindStreams();
	template <typename Stage>
	void bindStage(const MLStageBindings& used, StageCache& cache);

	id<MTLRenderCommandEncoder> m_encoder;
	uint32_t m_width = 0;
	uint32_t m_height = 0;
	MLPipelineKey m_key;
	MLShader* m_program = nullptr;
	bool m_pipelineDirty = true;
	/** Pipeline in use, and what it was looked up with. */
	const MLPipelineState* m_pipeline = nullptr;
	const MLShader* m_boundProgram = nullptr;
	MLPipelineKey m_boundKey;
	bool m_hasDepth = false;

	std::array<MLSlice, slots::kStreams> m_streams;
	std::array<Vector4, slots::kStreams> m_constants;
	/** Bit per location: a constant was set, or changed since it was bound. */
	uint32_t m_constantStreams = 0;
	uint32_t m_constantsDirty = 0;
	std::array<MLSlice, slots::kStreams> m_boundStreams;

	StageCache m_vertexCache;
	StageCache m_fragmentCache;
	MLCull m_cull = MLCull::None;
	int8_t m_depthState = -1;
	bool m_depthClamp = false;
	float m_biasConstant = 0.0f;
	float m_biasSlope = 0.0f;
};

/** Binds a texture to a slot for the draws that follow. */
void bindTexture(uint32_t slot, const Texture& texture);
/** Binds a texture without a wrapper, such as a cube map. */
void bindTexture(uint32_t slot, MLTextureKind kind, const MLTextureBinding& binding);

}  // namespace bird::metal

#endif	// BIRD_ML_RENDER_ENCODER_H
