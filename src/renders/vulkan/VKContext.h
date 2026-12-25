#ifndef BIRD_VK_CONTEXT_H
#define BIRD_VK_CONTEXT_H

#include <array>
#include <memory>

#include "VKDescriptors.h"
#include "VKDevice.h"
#include "VKFrames.h"
#include "VKPipelineCache.h"
#include "VKSamplerCache.h"
#include "VKUploads.h"

namespace bird::vk {

/**
 * What every Vulkan resource and pass shares. Exists once, from the
 * renderer's start to its shutdown, as an OpenGL context would.
 */
class VKContext {
   public:
	/** @param device Device all resources are created on. */
	explicit VKContext(std::shared_ptr<VKDevice> device);
	/** Waits for the GPU; resources that still exist keep the device alive. */
	~VKContext();
	VKContext(const VKContext&) = delete;
	VKContext& operator=(const VKContext&) = delete;

	/** @throws std::logic_error when the renderer has not started. */
	static VKContext& current();
	/** The context, or nullptr before the start and after shutdown. */
	static VKContext* find();

	const std::shared_ptr<VKDevice>& device() const {
		return m_device;
	}
	const VKCapabilities& capabilities() const {
		return m_device->capabilities();
	}
	VKSamplerCache& samplers() {
		return m_samplers;
	}
	VKDescriptors& descriptors() {
		return m_descriptors;
	}
	VKPipelineCache& pipelines() {
		return m_pipelines;
	}
	VKFrames& frames() {
		return m_frames;
	}
	VKUploads& uploads() {
		return m_uploads;
	}

	/** Zeros, for uniform blocks a draw leaves unset. */
	const VKSlice& emptyBlock() const {
		return m_emptyBlock;
	}
	/** A black texture of the type that a sampler binding expects. */
	const VKSampledImage& emptyTexture(uint32_t binding) const;
	/** Contents of kDefaultAttributeBinding. */
	VkBuffer defaultAttributes() const {
		return m_defaults ? m_defaults->handle() : VK_NULL_HANDLE;
	}

   private:
	void createDefaults();

	std::shared_ptr<VKDevice> m_device;
	VKSamplerCache m_samplers;
	VKDescriptors m_descriptors;
	VKPipelineCache m_pipelines;
	/** Default attributes at 0, zeros for blocks from kReadableTail on. */
	std::unique_ptr<VKStorage> m_defaults;
	std::unique_ptr<VKImage> m_empty2D;
	std::unique_ptr<VKImage> m_emptyDepth;
	std::unique_ptr<VKImage> m_emptyCube;
	std::unique_ptr<VKImage> m_emptyVolume;
	std::array<VKSampledImage, 4> m_emptyTextures;
	VKSlice m_emptyBlock;
	VKFrames m_frames;
	VKUploads m_uploads;
};

}  // namespace bird::vk

#endif	// BIRD_VK_CONTEXT_H
