#ifndef BIRD_VK_DESCRIPTORS_H
#define BIRD_VK_DESCRIPTORS_H

#include <array>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "../../build-tools/FormatHeaders.h"
#include "VKImage.h"
#include "VKMemory.h"

namespace bird::vk {

/** Uniform block bindings of the engine's shaders, 0 to 8. */
constexpr uint32_t kBlockCount = 9;
/** Of those, the first ones move by dynamic offset; every GPU allows 8. */
constexpr uint32_t kDynamicBlockCount = 8;
constexpr uint32_t kLocalTextureCount = format::SHADER_FIRST_ENGINE_SAMPLER;
constexpr uint32_t kEngineTextureCount = 10;
constexpr uint32_t kTextureCount = kLocalTextureCount + kEngineTextureCount;
constexpr uint32_t kMaxPushConstantBytes = 128;

/** The uniform blocks a draw reads, by binding. */
using VKBlockBindings = std::array<VKSlice, kBlockCount>;

/**
 * Descriptor set layouts shared by every graphics program, the pipeline
 * layout made of them (see format::ShaderDescriptorSet), and the sets.
 *
 * Sets are immutable and cached by what they refer to, so a material whose
 * textures stay the same is written once, not once per frame. Thread-safe.
 */
class VKDescriptors {
   public:
	explicit VKDescriptors(std::shared_ptr<VKDevice> device);
	~VKDescriptors();
	VKDescriptors(const VKDescriptors&) = delete;
	VKDescriptors& operator=(const VKDescriptors&) = delete;

	VkPipelineLayout pipelineLayout() const {
		return m_pipelineLayout;
	}
	/** Set of the uniform blocks. Offsets of dynamic blocks are not part of it. */
	VkDescriptorSet blocks(const VKBlockBindings& blocks);
	/** Set of the engine textures. */
	VkDescriptorSet engineTextures(const VKSampledImage* textures);
	/** Set of the material or pass textures. */
	VkDescriptorSet localTextures(const VKSampledImage* textures);
	/** Call once per frame: reclaims sets that went unused for a while. */
	void beginFrame();

   private:
	/** Identities of what a set refers to; unused words are zero. */
	using Key = std::array<uint64_t, kEngineTextureCount>;
	struct KeyHash {
		size_t operator()(const Key& key) const;
	};
	struct Entry {
		VkDescriptorSet set;
		uint64_t lastFrame;
	};
	struct Kind {
		VkDescriptorSetLayout layout = VK_NULL_HANDLE;
		std::unordered_map<Key, Entry, KeyHash> sets;
		std::vector<VkDescriptorSet> free;
	};

	/** @return A set for the key and whether it must be written. */
	std::pair<VkDescriptorSet, bool> acquire(Kind& kind, const Key& key);
	VkDescriptorSet textures(Kind& kind, const VKSampledImage* textures, uint32_t firstBinding,
			uint32_t count);
	VkDescriptorSet allocate(VkDescriptorSetLayout layout);

	std::shared_ptr<VKDevice> m_device;
	std::mutex m_mutex;
	std::array<Kind, 3> m_kinds;
	VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
	std::vector<VkDescriptorPool> m_pools;
	uint64_t m_frame = 0;
};

}  // namespace bird::vk

#endif	// BIRD_VK_DESCRIPTORS_H
