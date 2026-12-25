#include "VKBackend.h"

#include "VKBuffer.h"
#include "VKIBLEnvironment.h"
#include "VKMesh.h"
#include "VKPipeline.h"
#include "VKShader.h"
#include "VKTexture.h"

namespace bird::vk {

const char* VKBackend::name() const {
	return "Vulkan";
}

std::unique_ptr<GraphicsPipeline> VKBackend::createPipeline() {
	return std::make_unique<VKPipeline>();
}

std::unique_ptr<RawBuffer> VKBackend::createBuffer(
		BufferMode mode, void* data, size_t count, uint16_t elementSize) {
	return std::make_unique<VKBuffer>(mode, data, count, elementSize);
}

std::shared_ptr<Texture> VKBackend::createTexture(TextureDescription description) {
	return std::make_shared<VKTexture>(std::move(description));
}

std::shared_ptr<Mesh> VKBackend::createMesh(MeshStreams streams) {
	return std::make_shared<VKMesh>(std::move(streams.indices), std::move(streams.positions),
			std::move(streams.normals), std::move(streams.textureCoords),
			std::move(streams.tangents));
}

std::shared_ptr<Shader> VKBackend::createShader(
		const std::vector<std::pair<std::string, ShaderPipeline>>& stages) {
	return std::make_shared<VKShader>(stages);
}

std::shared_ptr<EnvironmentMap> VKBackend::createProceduralEnvironment(
		const SkyboxProceduralParams& params, const IBLQualitySettings& quality) {
	return VKIBLEnvironment::createProcedural(params, quality);
}

std::shared_ptr<EnvironmentMap> VKBackend::createEquirectangularEnvironment(
		const std::string& hdrImagePath, const IBLQualitySettings& quality) {
	return VKIBLEnvironment::createFromEquirectangular(
			loadEquirectangularImage(hdrImagePath), quality);
}

std::shared_ptr<EnvironmentMap> VKBackend::createEquirectangularEnvironment(const float* pixels,
		uint32_t width, uint32_t height, uint32_t channels, const IBLQualitySettings& quality) {
	return VKIBLEnvironment::createFromEquirectangular(
			copyEquirectangularPixels(pixels, width, height, channels), quality);
}

std::shared_ptr<EnvironmentMap> VKBackend::createCubemapEnvironment(
		const std::array<std::string, 6>& facePaths, const IBLQualitySettings& quality) {
	return VKIBLEnvironment::createFromCubemap(loadCubemapImage(facePaths), quality);
}

}  // namespace bird::vk
