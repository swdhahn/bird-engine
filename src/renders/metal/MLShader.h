#ifndef BIRD_ML_SHADER_H
#define BIRD_ML_SHADER_H

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../generic/Shader.h"
#include "MLApi.h"
#include "MLBindings.h"
#include "MLVertexLayout.h"

namespace bird::metal {

/** Color blending configurations used by the passes. */
enum class MLBlend : uint8_t {
	None,
	/** src * a + dst * (1 - a). */
	Alpha,
	/** src * a + dst; transparent additive materials. */
	AdditiveAlpha,
	/** src + dst; light accumulation. */
	Additive,
	/** src + dst * a; a = what fog leaves of the background. */
	Fog
};

/** Everything besides the program that Metal compiles into a pipeline. */
struct MLPipelineKey {
	static constexpr uint32_t kColorTargets = 4;

	MLVertexLayout vertices{};
	/** MTLPixelFormat of each target; 0 for none. */
	std::array<uint16_t, kColorTargets> colors{};
	uint16_t depth = MTLPixelFormatInvalid;
	MLBlend blend = MLBlend::None;
	/** Leaves discards out of the fragment stage; see MLRenderEncoder::setProgram(). */
	bool opaque = false;

	bool operator==(const MLPipelineKey& other) const {
		return vertices == other.vertices && colors == other.colors && depth == other.depth &&
			   blend == other.blend && opaque == other.opaque;
	}
};

struct MLPipelineKeyHash {
	size_t operator()(const MLPipelineKey& key) const;
};

/** The slots one stage of a pipeline reads. */
struct MLStageBindings {
	struct TextureSlot {
		uint8_t slot;
		MLTextureKind kind;
		bool depth;
	};
	std::vector<uint8_t> uniforms;
	std::vector<TextureSlot> textures;
	bool pushConstants = false;
};

/** A compiled pipeline and what must be bound before drawing with it. */
struct MLPipelineState {
	id<MTLRenderPipelineState> state = nil;
	MLStageBindings vertex;
	MLStageBindings fragment;
};

/**
 * A program made from the MSL variants of baked shader stages. Metal fixes
 * vertex layout, target formats and blending at compile time, so a program
 * keeps one pipeline per combination it is drawn with.
 */
class MLShader : public Shader {
   public:
	using Stages = std::vector<std::pair<std::string, ShaderPipeline>>;

	/**
	 * @param stages Source paths; each loads <path>.bird.
	 * @throws ShaderBinaryError when a .bird is missing or invalid.
	 * @throws std::runtime_error on a stage mismatch or compile error.
	 */
	explicit MLShader(const Stages& stages);

	/** Partial writes keep the rest of the block, as on other backends. */
	void setPushConstants(const void* data, uint32_t size, uint32_t offset = 0) override;
	/**
	 * Exchanges programs and pipelines; main thread only.
	 * @throws std::runtime_error, changing nothing, when the other program
	 *         cannot replace this one in the passes that draw with it.
	 */
	void swapFrom(Shader& other) override;

	/**
	 * The pipeline for a combination, compiled on first use. O(1) after.
	 * @throws std::runtime_error when Metal rejects the combination.
	 */
	const MLPipelineState& pipeline(const MLPipelineKey& key);
	/** The pipeline of a compute program. */
	id<MTLComputePipelineState> computePipeline() const { return m_compute; }

	/** Bit per attribute location the vertex stage reads. */
	uint32_t streamMask() const { return m_streamMask; }
	/** Bit per location the vertex stage reads as integers. */
	uint32_t integerStreams() const { return m_integerStreams; }
	const void* pushConstants() const { return m_pushConstants.data(); }
	/** Block size as Metal sees it: a multiple of 16. */
	uint32_t pushConstantBytes() const { return m_pushConstantBytes; }
	/** Changes whenever push constants or the program do. */
	uint64_t pushConstantVersion() const { return m_pushConstantVersion; }

   private:
	/** The fragment stage for a combination; nil when it would do nothing. */
	id<MTLFunction> fragmentFunction(const MLPipelineKey& key);
	MTLVertexDescriptor* describeVertices(const MLVertexLayout& layout) const;

	std::string m_name;
	id<MTLFunction> m_vertex = nil;
	id<MTLFunction> m_fragment = nil;
	/** Path and source of a fragment stage that may discard, else empty. */
	std::pair<std::string, std::string> m_discarding;
	id<MTLComputePipelineState> m_compute = nil;
	std::unordered_map<MLPipelineKey, MLPipelineState, MLPipelineKeyHash> m_pipelines;
	uint32_t m_integerStreams = 0;
	uint32_t m_streamMask = 0;
	uint32_t m_pushConstantSize = 0;
	uint32_t m_pushConstantBytes = 0;
	uint64_t m_pushConstantVersion = 0;
	alignas(16) std::array<uint8_t, slots::kPushConstantBytes> m_pushConstants{};
};

/** The Metal side of a program this backend created. */
inline MLShader& native(Shader& shader) {
	return static_cast<MLShader&>(shader);
}

}  // namespace bird::metal

#endif	// BIRD_ML_SHADER_H
