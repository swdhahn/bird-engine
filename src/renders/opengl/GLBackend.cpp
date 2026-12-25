#include "GLBackend.h"

#include "GLBuffer.h"
#include "GLFrameBuffer.h"
#include "GLIBLEnvironment.h"
#include "GLMesh.h"
#include "GLPipeline.h"
#include "GLShader.h"
#include "GLTexture.h"

namespace bird::gl {

const char* GLBackend::name() const {
	return "OpenGL";
}

std::unique_ptr<GraphicsPipeline> GLBackend::createPipeline() {
	return std::make_unique<GLPipeline>();
}

std::unique_ptr<RawBuffer> GLBackend::createBuffer(
		BufferMode mode, void* data, size_t count, uint16_t elementSize) {
	return std::make_unique<GLBuffer>(mode, data, count, elementSize);
}

std::shared_ptr<Texture> GLBackend::createTexture(TextureDescription description) {
	return GLTexture::create(std::move(description));
}

std::shared_ptr<Mesh> GLBackend::createMesh(MeshStreams streams) {
	return std::make_shared<GLMesh>(std::move(streams.indices), std::move(streams.positions),
			std::move(streams.normals), std::move(streams.textureCoords),
			std::move(streams.tangents));
}

std::shared_ptr<Shader> GLBackend::createShader(
		const std::vector<std::pair<std::string, ShaderPipeline>>& stages) {
	return std::make_shared<GLShader>(stages);
}

std::unique_ptr<FrameBuffer> GLBackend::createFrameBuffer(uint32_t width, uint32_t height,
		std::vector<std::shared_ptr<Texture>> colorAttachments,
		std::shared_ptr<Texture> depthAttachment, std::shared_ptr<Shader> shader,
		uint8_t options) {
	return std::make_unique<GLFrameBuffer>(width, height, std::move(colorAttachments),
			std::move(depthAttachment), std::move(shader), options);
}

std::shared_ptr<EnvironmentMap> GLBackend::createProceduralEnvironment(
		const SkyboxProceduralParams& params, const IBLQualitySettings& quality) {
	return GLIBLEnvironment::createProcedural(params, quality);
}

std::shared_ptr<EnvironmentMap> GLBackend::createEquirectangularEnvironment(
		const std::string& hdrImagePath, const IBLQualitySettings& quality) {
	return GLIBLEnvironment::createFromEquirectangular(hdrImagePath, quality);
}

std::shared_ptr<EnvironmentMap> GLBackend::createEquirectangularEnvironment(const float* pixels,
		uint32_t width, uint32_t height, uint32_t channels, const IBLQualitySettings& quality) {
	return GLIBLEnvironment::createFromEquirectangularPixels(
			pixels, width, height, channels, quality);
}

std::shared_ptr<EnvironmentMap> GLBackend::createCubemapEnvironment(
		const std::array<std::string, 6>& facePaths, const IBLQualitySettings& quality) {
	return GLIBLEnvironment::createFromCubemapFaces(facePaths, quality);
}

}  // namespace bird::gl
