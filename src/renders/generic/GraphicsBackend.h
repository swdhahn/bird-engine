#ifndef BIRD_GRAPHICS_BACKEND_H
#define BIRD_GRAPHICS_BACKEND_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../GraphicsConstants.h"
#include "EnvironmentMap.h"
#include "FrameBuffer.h"
#include "Mesh.h"
#include "RawBuffer.h"
#include "Shader.h"
#include "Texture.h"

namespace bird {

class GraphicsPipeline;

/** The vertex and index streams a mesh is created from. */
struct MeshStreams {
	std::unique_ptr<Buffer<uint32_t>> indices;
	std::unique_ptr<Buffer<float>> positions;
	std::unique_ptr<Buffer<float>> normals;
	std::unique_ptr<Buffer<float, 2>> textureCoords;
	std::unique_ptr<Buffer<float, 4>> tangents;
};

/**
 * Creates the GPU resources of one graphics API. The resource builders
 * (BufferBuilder, TextureBuilder, ...) call the active backend, so adding an
 * API means adding one subclass and naming it in GraphicsBackends.cpp.
 *
 * Every method throws std::runtime_error unless overridden, so a backend may
 * grow one resource type at a time.
 */
class GraphicsBackend {
   public:
	virtual ~GraphicsBackend() = default;

	/** Human-readable API name, used in messages. */
	virtual const char* name() const = 0;

	/** Creates the renderer. It opens its window in GraphicsPipeline::init(). */
	virtual std::unique_ptr<GraphicsPipeline> createPipeline();

	/**
	 * @param data Initial contents that outlive the buffer, or nullptr.
	 * @param count Number of elements.
	 * @param elementSize Bytes per element.
	 */
	virtual std::unique_ptr<RawBuffer> createBuffer(
			BufferMode mode, void* data, size_t count, uint16_t elementSize);

	virtual std::shared_ptr<Texture> createTexture(TextureDescription description);

	virtual std::shared_ptr<Mesh> createMesh(MeshStreams streams);

	/** @param stages Ordered (source path, stage) pairs; never empty. */
	virtual std::shared_ptr<Shader> createShader(
			const std::vector<std::pair<std::string, ShaderPipeline>>& stages);

	virtual std::unique_ptr<FrameBuffer> createFrameBuffer(uint32_t width, uint32_t height,
			std::vector<std::shared_ptr<Texture>> colorAttachments,
			std::shared_ptr<Texture> depthAttachment, std::shared_ptr<Shader> shader,
			uint8_t options);

	/** The four sources of an environment; see the EnvironmentMap functions. */
	virtual std::shared_ptr<EnvironmentMap> createProceduralEnvironment(
			const SkyboxProceduralParams& params, const IBLQualitySettings& quality);
	virtual std::shared_ptr<EnvironmentMap> createEquirectangularEnvironment(
			const std::string& hdrImagePath, const IBLQualitySettings& quality);
	virtual std::shared_ptr<EnvironmentMap> createEquirectangularEnvironment(const float* pixels,
			uint32_t width, uint32_t height, uint32_t channels, const IBLQualitySettings& quality);
	virtual std::shared_ptr<EnvironmentMap> createCubemapEnvironment(
			const std::array<std::string, 6>& facePaths, const IBLQualitySettings& quality);

   protected:
	/** @throws std::runtime_error naming this backend and the missing feature. */
	[[noreturn]] void unsupported(const char* feature) const;
};

/**
 * The backend of a pipeline type.
 * @throws std::runtime_error when this build does not contain it.
 */
GraphicsBackend& graphicsBackend(GraphicsPipelineType type);

/** The backend of currentGraphicsPipeline(). */
GraphicsBackend& activeGraphicsBackend();

}  // namespace bird

#endif	// BIRD_GRAPHICS_BACKEND_H
