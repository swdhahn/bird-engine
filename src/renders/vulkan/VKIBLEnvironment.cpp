#include "VKIBLEnvironment.h"

#include <algorithm>
#include <glm/gtc/packing.hpp>
#include <stdexcept>
#include <vector>

#include "../../Application.h"
#include "../../util/ResourceManager.h"
#include "../generic/GpuLayouts.h"
#include "../generic/PrimitiveMeshes.h"
#include "VKDrawCommands.h"

namespace bird::vk {

namespace {

constexpr VkFormat kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr uint32_t kFaces = 6;

/** Resources that do not depend on the environment, created on first use. */
struct SharedResources {
	std::shared_ptr<Mesh> cube;
	std::unique_ptr<VKImage> brdfLut;
};
SharedResources s_shared;

ResourceManager& resourceManager() {
	if (RESOURCE_MANAGER == nullptr) {
		throw std::logic_error("VKIBLEnvironment: construct the ResourceManager first");
	}
	return *RESOURCE_MANAGER;
}

std::unique_ptr<VKImage> createCubemap(uint32_t size, uint32_t levels) {
	VKContext& context = VKContext::current();
	VKSampling sampling;
	sampling.clampToEdge = true;
	sampling.mipmaps = levels > 1;
	VKImageDescription description;
	description.format = kFormat;
	description.extent = {size, size, 1};
	description.levels = levels;
	description.layers = kFaces;
	description.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
	description.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
						VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	description.sampler = context.samplers().get(sampling);
	return std::make_unique<VKImage>(context.device(), description);
}

uint32_t fullMipCount(uint32_t size) {
	uint32_t levels = 1;
	while (size >>= 1) levels++;
	return levels;
}

/** Draws each face of one level with the program bound to it. */
void drawFaces(VKCommands& commands, const Shader& shader, VKImage& cubemap, uint32_t level,
		const Vector4& params) {
	static const auto faces = ibl::cubemapCaptureViewProjections();
	const auto& program = static_cast<const VKShader&>(shader);
	for (uint32_t face = 0; face < kFaces; face++) {
		VKRenderPass pass;
		pass.colors.resize(1);
		pass.colors[0].image = &cubemap;
		pass.colors[0].discard = true;
		pass.colors[0].level = level;
		pass.colors[0].layer = face;
		commands.beginRendering(pass);
		commands.setState({});
		commands.bindProgram(program);
		commands.pushConstants(IBLPrefilterPushConstants{faces[face], params});
		drawMesh(commands, program, VKIBLEnvironment::skyCube());
		commands.endRendering();
	}
}

/** Half floats, the largest of them for brighter pixels. */
std::vector<uint16_t> packHalf(const std::vector<float>& pixels) {
	constexpr float kLargest = 65504.0f;
	std::vector<uint16_t> packed(pixels.size());
	std::transform(pixels.begin(), pixels.end(), packed.begin(),
			[kLargest](float value) { return glm::packHalf1x16(std::min(value, kLargest)); });
	return packed;
}

/** Prepares drawFaces(); call it before recording or binding anything. */
std::shared_ptr<Shader> loadCubemapShader(const char* fragment) {
	// Uploading the cube may submit the frame, which ends a pass and unbinds all.
	VKIBLEnvironment::skyCube();
	return resourceManager().loadShader("assets/shaders/ibl_cubemap.vert", fragment);
}

const VKImage& brdfLut() {
	if (s_shared.brdfLut) return *s_shared.brdfLut;
	VKContext& context = VKContext::current();
	const auto shader = resourceManager().loadShader(
			"assets/shaders/passthrough.vert", "assets/shaders/ibl_brdf_lut.frag");
	VKSampling sampling;
	sampling.clampToEdge = true;
	VKImageDescription description;
	description.format = VK_FORMAT_R16G16_SFLOAT;
	description.extent = {ibl::kBrdfLutSize, ibl::kBrdfLutSize, 1};
	description.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	description.sampler = context.samplers().get(sampling);
	s_shared.brdfLut = std::make_unique<VKImage>(context.device(), description);
	VKRenderPass pass;
	pass.colors.resize(1);
	pass.colors[0].image = s_shared.brdfLut.get();
	pass.colors[0].discard = true;
	VKCommands& commands = context.frames().commands();
	commands.beginRendering(pass);
	commands.setState({});
	const auto& program = static_cast<const VKShader&>(*shader);
	commands.bindProgram(program);
	drawFullscreenQuad(commands, program);
	commands.endRendering();
	commands.transition(*s_shared.brdfLut, VKUse::Sampled);
	return *s_shared.brdfLut;
}

}  // namespace

const Mesh& VKIBLEnvironment::skyCube() {
	if (!s_shared.cube) s_shared.cube = buildPositionMesh(generateSkyCube());
	return *s_shared.cube;
}

void VKIBLEnvironment::releaseSharedResources() {
	s_shared = {};
}

VKIBLEnvironment::VKIBLEnvironment(std::unique_ptr<VKImage> sky, const IBLQualitySettings& quality)
	: EnvironmentMap(sky->extent().width, quality.irradianceSize, quality.prefilterSize,
			  quality.prefilterMipLevels),
	  m_sky(std::move(sky)),
	  m_irradiance(createCubemap(m_irradianceSize, 1)),
	  m_reflections(createCubemap(m_prefilterSize,
			  std::min(m_prefilterMipLevels, fullMipCount(m_prefilterSize)))) {
	const auto irradiance = loadCubemapShader("assets/shaders/ibl_irradiance.frag");
	const auto prefilter = loadCubemapShader("assets/shaders/ibl_prefilter.frag");
	VKCommands& commands = VKContext::current().frames().commands();
	commands.bindTexture(0, m_sky->sampled());
	drawFaces(commands, *irradiance, *m_irradiance, 0, Vector4(0.0f));
	for (uint32_t level = 0; level < m_reflections->description().levels; level++) {
		const float roughness = ibl::prefilterRoughnessForMip(level, m_prefilterMipLevels);
		drawFaces(commands, *prefilter, *m_reflections, level,
				Vector4(roughness, static_cast<float>(m_environmentSize), 0.0f, 0.0f));
	}
	commands.transition(
			{{m_irradiance.get(), VKUse::Sampled}, {m_reflections.get(), VKUse::Sampled}});
	brdfLut();	// now, rather than in the first frame that needs it
}

std::shared_ptr<VKIBLEnvironment> VKIBLEnvironment::createProcedural(
		const SkyboxProceduralParams& params, const IBLQualitySettings& requested) {
	const IBLQualitySettings quality = ibl::sanitizeQualitySettings(requested);
	const auto shader = loadCubemapShader("assets/shaders/ibl_procedural_sky.frag");
	VKFrames& frames = VKContext::current().frames();
	auto sky = createCubemap(quality.environmentSize, fullMipCount(quality.environmentSize));
	const ProceduralSkyUBOData block = ibl::packProceduralSkyUBO(params);
	frames.commands().bindBlock(
			UBO_BINDING_MATERIAL, frames.memory().uniform(&block, sizeof(block)));
	drawFaces(frames.commands(), *shader, *sky, 0, Vector4(0.0f));
	recordMipmaps(frames.commands().handle(), *sky, VKUse::ColorTarget);
	return std::shared_ptr<VKIBLEnvironment>(new VKIBLEnvironment(std::move(sky), quality));
}

std::shared_ptr<VKIBLEnvironment> VKIBLEnvironment::createFromEquirectangular(
		const EnvironmentImage& image, const IBLQualitySettings& requested) {
	const IBLQualitySettings quality = ibl::sanitizeQualitySettings(requested);
	const auto shader = loadCubemapShader("assets/shaders/ibl_equirect_to_cube.frag");
	VKContext& context = VKContext::current();
	VKSampling sampling;
	sampling.clampToEdge = true;
	VKImageDescription description;
	description.format = kFormat;
	description.extent = {image.width, image.height, 1};
	description.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	description.sampler = context.samplers().get(sampling);
	VKImage source(context.device(), description);
	const std::vector<uint16_t> pixels = packHalf(image.pixels);
	context.uploads().fillImage(source, pixels.data(), pixels.size() * sizeof(uint16_t));

	auto sky = createCubemap(quality.environmentSize, fullMipCount(quality.environmentSize));
	VKCommands& commands = context.frames().commands();
	commands.bindTexture(0, source.sampled());
	drawFaces(commands, *shader, *sky, 0, Vector4(0.0f));
	recordMipmaps(commands.handle(), *sky, VKUse::ColorTarget);
	return std::shared_ptr<VKIBLEnvironment>(new VKIBLEnvironment(std::move(sky), quality));
}

std::shared_ptr<VKIBLEnvironment> VKIBLEnvironment::createFromCubemap(
		const EnvironmentImage& image, const IBLQualitySettings& requested) {
	auto sky = createCubemap(image.width, fullMipCount(image.width));
	const std::vector<uint16_t> pixels = packHalf(image.pixels);
	VKContext::current().uploads().fillImage(
			*sky, pixels.data(), pixels.size() * sizeof(uint16_t));
	return std::shared_ptr<VKIBLEnvironment>(
			new VKIBLEnvironment(std::move(sky), ibl::sanitizeQualitySettings(requested)));
}

void VKIBLEnvironment::bindForSampling(
		VKCommands& commands, const EnvironmentMap* environment) {
	const VKContext& context = VKContext::current();
	const auto* source = static_cast<const VKIBLEnvironment*>(environment);
	const auto bind = [&](uint32_t binding, const VKImage* image) {
		commands.bindTexture(binding, image ? image->sampled() : context.emptyTexture(binding));
	};
	bind(SAMPLER_BINDING_IBL_IRRADIANCE, source ? source->m_irradiance.get() : nullptr);
	bind(SAMPLER_BINDING_IBL_PREFILTER, source ? source->m_reflections.get() : nullptr);
	bind(SAMPLER_BINDING_IBL_BRDF_LUT, source ? &brdfLut() : nullptr);
}

}  // namespace bird::vk
