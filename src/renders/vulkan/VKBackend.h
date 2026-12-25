#ifndef BIRD_VK_BACKEND_H
#define BIRD_VK_BACKEND_H

#include "../generic/GraphicsBackend.h"

namespace bird::vk {

/** Vulkan 1.2, through MoltenVK on macOS. */
class VKBackend final : public GraphicsBackend {
   public:
	const char* name() const override;
	std::unique_ptr<GraphicsPipeline> createPipeline() override;
	std::unique_ptr<RawBuffer> createBuffer(
			BufferMode mode, void* data, size_t count, uint16_t elementSize) override;
	std::shared_ptr<Texture> createTexture(TextureDescription description) override;
	std::shared_ptr<Mesh> createMesh(MeshStreams streams) override;
	std::shared_ptr<Shader> createShader(
			const std::vector<std::pair<std::string, ShaderPipeline>>& stages) override;
	std::shared_ptr<EnvironmentMap> createProceduralEnvironment(
			const SkyboxProceduralParams& params, const IBLQualitySettings& quality) override;
	std::shared_ptr<EnvironmentMap> createEquirectangularEnvironment(
			const std::string& hdrImagePath, const IBLQualitySettings& quality) override;
	std::shared_ptr<EnvironmentMap> createEquirectangularEnvironment(const float* pixels,
			uint32_t width, uint32_t height, uint32_t channels,
			const IBLQualitySettings& quality) override;
	std::shared_ptr<EnvironmentMap> createCubemapEnvironment(
			const std::array<std::string, 6>& facePaths,
			const IBLQualitySettings& quality) override;
};

}  // namespace bird::vk

#endif	// BIRD_VK_BACKEND_H
