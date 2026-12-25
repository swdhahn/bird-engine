#include "MLBackend.h"

#include "MLBuffer.h"
#include "MLContext.h"
#include "MLIBLEnvironment.h"
#include "MLMesh.h"
#include "MLPipeline.h"
#include "MLShader.h"
#include "MLTexture.h"

namespace bird::metal {

const char* MLBackend::name() const {
	return "Metal";
}

std::unique_ptr<GraphicsPipeline> MLBackend::createPipeline() {
	MLContext::current();  // fails here, before a window opens
	return std::make_unique<MLPipeline>();
}

std::unique_ptr<RawBuffer> MLBackend::createBuffer(
		BufferMode mode, void* data, size_t count, uint16_t elementSize) {
	return std::make_unique<MLBuffer>(mode, data, count, elementSize);
}

std::shared_ptr<Texture> MLBackend::createTexture(TextureDescription description) {
	return MLTexture::create(std::move(description));
}

std::shared_ptr<Mesh> MLBackend::createMesh(MeshStreams streams) {
	return std::make_shared<MLMesh>(std::move(streams.indices), std::move(streams.positions),
			std::move(streams.normals), std::move(streams.textureCoords),
			std::move(streams.tangents));
}

std::shared_ptr<Shader> MLBackend::createShader(
		const std::vector<std::pair<std::string, ShaderPipeline>>& stages) {
	return std::make_shared<MLShader>(stages);
}

std::shared_ptr<EnvironmentMap> MLBackend::createProceduralEnvironment(
		const SkyboxProceduralParams& params, const IBLQualitySettings& quality) {
	return MLIBLEnvironment::createProcedural(params, quality);
}

std::shared_ptr<EnvironmentMap> MLBackend::createEquirectangularEnvironment(
		const std::string& hdrImagePath, const IBLQualitySettings& quality) {
	return MLIBLEnvironment::createFromEquirectangular(hdrImagePath, quality);
}

std::shared_ptr<EnvironmentMap> MLBackend::createEquirectangularEnvironment(const float* pixels,
		uint32_t width, uint32_t height, uint32_t channels, const IBLQualitySettings& quality) {
	return MLIBLEnvironment::createFromEquirectangularPixels(
			pixels, width, height, channels, quality);
}

std::shared_ptr<EnvironmentMap> MLBackend::createCubemapEnvironment(
		const std::array<std::string, 6>& facePaths, const IBLQualitySettings& quality) {
	return MLIBLEnvironment::createFromCubemapFaces(facePaths, quality);
}

}  // namespace bird::metal
