#include "VKContext.h"

#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <vector>

#include "../../diagnostics/Logger.h"
#include "../../serialization/SaveGame.h"
#include "../generic/GpuLayouts.h"

namespace bird::vk {

namespace {

VKContext* s_current = nullptr;

/** Compiled pipelines depend on the driver only, so all games share them. */
std::string pipelineFile() {
	try {
		const std::filesystem::path directory = SaveGame::getUserDataDirectory("BirdEngine");
		return (directory / "vulkan-pipelines.cache").string();
	} catch (const std::exception& error) {
		BIRD_LOG_WARN("Vulkan", std::string("Pipelines are not kept: ") + error.what());
		return "";
	}
}

enum EmptyTexture { EMPTY_2D, EMPTY_DEPTH, EMPTY_CUBE, EMPTY_VOLUME };

EmptyTexture emptyTextureFor(uint32_t binding) {
	switch (binding) {
		case SAMPLER_BINDING_SHADOW_DIRECTIONAL:
		case SAMPLER_BINDING_SHADOW_LOCAL:
			return EMPTY_DEPTH;
		case SAMPLER_BINDING_IBL_IRRADIANCE:
		case SAMPLER_BINDING_IBL_PREFILTER:
			return EMPTY_CUBE;
		case SAMPLER_BINDING_FOG_GRID:
			return EMPTY_VOLUME;
		default:
			return EMPTY_2D;
	}
}

}  // namespace

VKContext::VKContext(std::shared_ptr<VKDevice> device)
	: m_device(std::move(device)),
	  m_samplers(m_device),
	  m_descriptors(m_device),
	  m_pipelines(m_device, m_descriptors.pipelineLayout(), pipelineFile()),
	  m_frames(*this),
	  m_uploads(m_frames) {
	if (s_current) throw std::logic_error("VKContext: only one may exist at a time");
	s_current = this;
	createDefaults();
}

VKContext::~VKContext() {
	m_frames.finish();
	s_current = nullptr;
}

VKContext& VKContext::current() {
	if (!s_current) throw std::logic_error("VKContext: the Vulkan renderer has not started");
	return *s_current;
}

VKContext* VKContext::find() {
	return s_current;
}

const VKSampledImage& VKContext::emptyTexture(uint32_t binding) const {
	return m_emptyTextures[emptyTextureFor(binding)];
}

void VKContext::createDefaults() {
	constexpr VkDeviceSize kZeros = VKFrameMemory::kReadableTail;
	std::vector<uint8_t> bytes(2 * kZeros);
	const struct {
		float floats[4] = {0.0f, 0.0f, 0.0f, 1.0f};
		uint32_t integers[4] = {0, 0, 0, 1};
	} attributes;
	std::memcpy(bytes.data(), &attributes, sizeof(attributes));
	m_defaults = std::make_unique<VKStorage>(m_device, bytes.size(),
			VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
			VKMemoryKind::Device);
	m_uploads.fillBuffer(*m_defaults, bytes.data(), bytes.size());
	m_emptyBlock = {m_defaults->handle(), kZeros, nullptr, m_defaults->id()};

	VKSampling clamp;
	clamp.clampToEdge = true;
	VKImageDescription description;
	description.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	description.sampler = m_samplers.get(clamp);
	const uint32_t black[6] = {0xFF000000, 0xFF000000, 0xFF000000, 0xFF000000, 0xFF000000,
			0xFF000000};
	m_empty2D = std::make_unique<VKImage>(m_device, description);
	m_uploads.fillImage(*m_empty2D, black, 4);
	description.viewType = VK_IMAGE_VIEW_TYPE_3D;
	m_emptyVolume = std::make_unique<VKImage>(m_device, description);
	m_uploads.fillImage(*m_emptyVolume, black, 4);
	description.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
	description.layers = 6;
	m_emptyCube = std::make_unique<VKImage>(m_device, description);
	m_uploads.fillImage(*m_emptyCube, black, sizeof(black));

	// The farthest depth, so that nothing is in shadow.
	clamp.depthCompare = true;
	VKImageDescription depth;
	depth.format = VK_FORMAT_D32_SFLOAT;
	depth.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	depth.sampler = m_samplers.get(clamp);
	m_emptyDepth = std::make_unique<VKImage>(m_device, depth);
	VKRenderPass clear;
	clear.depth.image = m_emptyDepth.get();
	clear.depth.clear = true;
	clear.depth.clearValue.depthStencil = {1.0f, 0};
	VKCommands& commands = m_frames.commands();
	commands.beginRendering(clear);
	commands.endRendering();
	commands.transition(*m_emptyDepth, VKUse::Sampled);

	m_emptyTextures[EMPTY_2D] = m_empty2D->sampled();
	m_emptyTextures[EMPTY_DEPTH] = m_emptyDepth->sampled();
	m_emptyTextures[EMPTY_CUBE] = m_emptyCube->sampled();
	m_emptyTextures[EMPTY_VOLUME] = m_emptyVolume->sampled();
	commands.resetBindings();
}

}  // namespace bird::vk
