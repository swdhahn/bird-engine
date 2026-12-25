#include "GraphicsBackend.h"

#include <stdexcept>

#include "../GraphicsPipeline.h"

namespace bird {

void GraphicsBackend::unsupported(const char* feature) const {
	throw std::runtime_error(
			std::string("The ") + name() + " graphics backend does not support " + feature + ".");
}

std::unique_ptr<GraphicsPipeline> GraphicsBackend::createPipeline() {
	unsupported("rendering");
}

std::unique_ptr<RawBuffer> GraphicsBackend::createBuffer(BufferMode, void*, size_t, uint16_t) {
	unsupported("buffers");
}

std::shared_ptr<Texture> GraphicsBackend::createTexture(TextureDescription) {
	unsupported("textures");
}

std::shared_ptr<Mesh> GraphicsBackend::createMesh(MeshStreams) {
	unsupported("meshes");
}

std::shared_ptr<Shader> GraphicsBackend::createShader(
		const std::vector<std::pair<std::string, ShaderPipeline>>&) {
	unsupported("shaders");
}

std::unique_ptr<FrameBuffer> GraphicsBackend::createFrameBuffer(uint32_t, uint32_t,
		std::vector<std::shared_ptr<Texture>>, std::shared_ptr<Texture>, std::shared_ptr<Shader>,
		uint8_t) {
	unsupported("framebuffers");
}

std::shared_ptr<EnvironmentMap> GraphicsBackend::createProceduralEnvironment(
		const SkyboxProceduralParams&, const IBLQualitySettings&) {
	unsupported("environment maps");
}

std::shared_ptr<EnvironmentMap> GraphicsBackend::createEquirectangularEnvironment(
		const std::string&, const IBLQualitySettings&) {
	unsupported("environment maps");
}

std::shared_ptr<EnvironmentMap> GraphicsBackend::createEquirectangularEnvironment(
		const float*, uint32_t, uint32_t, uint32_t, const IBLQualitySettings&) {
	unsupported("environment maps");
}

std::shared_ptr<EnvironmentMap> GraphicsBackend::createCubemapEnvironment(
		const std::array<std::string, 6>&, const IBLQualitySettings&) {
	unsupported("environment maps");
}

}  // namespace bird
