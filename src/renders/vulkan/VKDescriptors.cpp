#include "VKDescriptors.h"

#include <iterator>

#include "../generic/GpuLayouts.h"

namespace bird::vk {

namespace {

constexpr VkShaderStageFlags kStages =
		VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
constexpr uint32_t kSetsPerPool = 256;
/** Frames an unused set is kept: longer than any frame stays in flight. */
constexpr uint64_t kKeepFrames = 120;

/** Bytes each block binding reads; the largest block declared for it. */
constexpr std::array<VkDeviceSize, kBlockCount> kBlockSizes = {sizeof(GlobalUBOData),
		sizeof(ProceduralSkyUBOData), sizeof(LightsUBOData), sizeof(ShadowUBOData),
		sizeof(SkinningUBOData), sizeof(CustomMaterialUBOData), sizeof(WindUBOData),
		sizeof(FogUBOData), sizeof(FogVolumesUBOData)};
static_assert(sizeof(ProceduralSkyUBOData) >= sizeof(MaterialUBOData), "they share binding 1");
static_assert(sizeof(SkinningUBOData) <= VKFrameMemory::kReadableTail, "blocks may overrun");

VkDescriptorSetLayout createLayout(
		VkDevice device, const std::vector<VkDescriptorSetLayoutBinding>& bindings) {
	VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	info.bindingCount = static_cast<uint32_t>(bindings.size());
	info.pBindings = bindings.data();
	VkDescriptorSetLayout layout = VK_NULL_HANDLE;
	check(vkCreateDescriptorSetLayout(device, &info, nullptr, &layout),
			"vkCreateDescriptorSetLayout");
	return layout;
}

VkDescriptorSetLayout createTextureLayout(VkDevice device, uint32_t first, uint32_t count) {
	std::vector<VkDescriptorSetLayoutBinding> bindings;
	for (uint32_t i = 0; i < count; i++) {
		bindings.push_back(
				{first + i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, kStages, nullptr});
	}
	return createLayout(device, bindings);
}

VkDescriptorType blockType(uint32_t binding) {
	return binding < kDynamicBlockCount ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC
										: VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
}

}  // namespace

VKDescriptors::VKDescriptors(std::shared_ptr<VKDevice> device) : m_device(std::move(device)) {
	std::vector<VkDescriptorSetLayoutBinding> blocks;
	for (uint32_t i = 0; i < kBlockCount; i++) {
		blocks.push_back({i, blockType(i), 1, kStages, nullptr});
	}
	const VkDevice handle = m_device->handle();
	m_kinds[format::SHADER_SET_BLOCKS].layout = createLayout(handle, blocks);
	m_kinds[format::SHADER_SET_ENGINE_TEXTURES].layout =
			createTextureLayout(handle, kLocalTextureCount, kEngineTextureCount);
	m_kinds[format::SHADER_SET_LOCAL_TEXTURES].layout =
			createTextureLayout(handle, 0, kLocalTextureCount);
	std::vector<VkDescriptorSetLayoutBinding> storage;
	for (uint32_t i = 0; i < kStorageBufferCount; i++) {
		storage.push_back({i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT,
				nullptr});
	}
	storage.push_back({kStorageImageBinding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
			VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
	m_kinds[format::SHADER_SET_STORAGE].layout = createLayout(handle, storage);

	std::array<VkDescriptorSetLayout, kSetCount> layouts;
	for (size_t i = 0; i < layouts.size(); i++) layouts[i] = m_kinds[i].layout;
	const VkPushConstantRange push{kStages, 0, kMaxPushConstantBytes};
	VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
	info.setLayoutCount = static_cast<uint32_t>(layouts.size());
	info.pSetLayouts = layouts.data();
	info.pushConstantRangeCount = 1;
	info.pPushConstantRanges = &push;
	check(vkCreatePipelineLayout(handle, &info, nullptr, &m_pipelineLayout),
			"vkCreatePipelineLayout");
}

VKDescriptors::~VKDescriptors() {
	std::array<VkDescriptorSetLayout, kSetCount> layouts;
	for (size_t i = 0; i < layouts.size(); i++) layouts[i] = m_kinds[i].layout;
	VKDevice* device = m_device.get();
	device->retire([device, layouts, pools = m_pools, pipelineLayout = m_pipelineLayout] {
		for (const VkDescriptorPool pool : pools) {
			vkDestroyDescriptorPool(device->handle(), pool, nullptr);
		}
		vkDestroyPipelineLayout(device->handle(), pipelineLayout, nullptr);
		for (const VkDescriptorSetLayout layout : layouts) {
			vkDestroyDescriptorSetLayout(device->handle(), layout, nullptr);
		}
	});
}

size_t VKDescriptors::KeyHash::operator()(const Key& key) const {
	uint64_t hash = 0xcbf29ce484222325ull;
	for (const uint64_t word : key) hash = (hash ^ word) * 0x100000001b3ull;
	return static_cast<size_t>(hash ^ (hash >> 32));
}

VkDescriptorSet VKDescriptors::allocate(VkDescriptorSetLayout layout) {
	VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
	info.descriptorSetCount = 1;
	info.pSetLayouts = &layout;
	VkDescriptorSet set = VK_NULL_HANDLE;
	if (!m_pools.empty()) {
		info.descriptorPool = m_pools.back();
		if (vkAllocateDescriptorSets(m_device->handle(), &info, &set) == VK_SUCCESS) return set;
	}
	const VkDescriptorPoolSize sizes[] = {
			{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSetsPerPool * kEngineTextureCount},
			{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kSetsPerPool * kDynamicBlockCount},
			{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kSetsPerPool},
			{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSetsPerPool * kStorageBufferCount},
			{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSetsPerPool}};
	VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
	pool.maxSets = kSetsPerPool;
	pool.poolSizeCount = static_cast<uint32_t>(std::size(sizes));
	pool.pPoolSizes = sizes;
	check(vkCreateDescriptorPool(m_device->handle(), &pool, nullptr, &m_pools.emplace_back()),
			"vkCreateDescriptorPool");
	info.descriptorPool = m_pools.back();
	check(vkAllocateDescriptorSets(m_device->handle(), &info, &set), "vkAllocateDescriptorSets");
	return set;
}

std::pair<VkDescriptorSet, bool> VKDescriptors::acquire(Kind& kind, const Key& key) {
	const auto [found, inserted] = kind.sets.try_emplace(key);
	Entry& entry = found->second;
	entry.lastFrame = m_frame;
	if (!inserted) return {entry.set, false};
	if (kind.free.empty()) {
		entry.set = allocate(kind.layout);
	} else {
		entry.set = kind.free.back();
		kind.free.pop_back();
	}
	return {entry.set, true};
}

VkDescriptorSet VKDescriptors::blocks(const VKBlockBindings& blocks) {
	Key key{};
	static_assert(kBlockCount < std::tuple_size_v<Key>, "the fixed offset takes one word");
	for (uint32_t i = 0; i < kBlockCount; i++) key[i] = blocks[i].bufferId;
	key[kBlockCount] = blocks[kBlockCount - 1].offset;
	std::lock_guard<std::mutex> lock(m_mutex);
	const auto [set, fresh] = acquire(m_kinds[format::SHADER_SET_BLOCKS], key);
	if (!fresh) return set;
	std::array<VkDescriptorBufferInfo, kBlockCount> buffers;
	std::array<VkWriteDescriptorSet, kBlockCount> writes;
	for (uint32_t i = 0; i < kBlockCount; i++) {
		buffers[i] = {blocks[i].buffer, i < kDynamicBlockCount ? 0 : blocks[i].offset,
				kBlockSizes[i]};
		writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		writes[i].dstSet = set;
		writes[i].dstBinding = i;
		writes[i].descriptorCount = 1;
		writes[i].descriptorType = blockType(i);
		writes[i].pBufferInfo = &buffers[i];
	}
	vkUpdateDescriptorSets(m_device->handle(), kBlockCount, writes.data(), 0, nullptr);
	return set;
}

VkDescriptorSet VKDescriptors::textures(
		Kind& kind, const VKSampledImage* textures, uint32_t firstBinding, uint32_t count) {
	Key key{};
	for (uint32_t i = 0; i < count; i++) key[i] = textures[i].id;
	std::lock_guard<std::mutex> lock(m_mutex);
	const auto [set, fresh] = acquire(kind, key);
	if (!fresh) return set;
	std::array<VkDescriptorImageInfo, kEngineTextureCount> images;
	std::array<VkWriteDescriptorSet, kEngineTextureCount> writes;
	for (uint32_t i = 0; i < count; i++) {
		images[i] = {textures[i].sampler, textures[i].view, textures[i].layout};
		writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		writes[i].dstSet = set;
		writes[i].dstBinding = firstBinding + i;
		writes[i].descriptorCount = 1;
		writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		writes[i].pImageInfo = &images[i];
	}
	vkUpdateDescriptorSets(m_device->handle(), count, writes.data(), 0, nullptr);
	return set;
}

VkDescriptorSet VKDescriptors::engineTextures(const VKSampledImage* images) {
	return textures(m_kinds[format::SHADER_SET_ENGINE_TEXTURES], images, kLocalTextureCount,
			kEngineTextureCount);
}

VkDescriptorSet VKDescriptors::localTextures(const VKSampledImage* images) {
	return textures(m_kinds[format::SHADER_SET_LOCAL_TEXTURES], images, 0, kLocalTextureCount);
}

VkDescriptorSet VKDescriptors::storage(const VKStorageBindings& storage) {
	Key key{};
	for (uint32_t i = 0; i < kStorageBufferCount; i++) {
		if (storage.buffers[i]) key[i] = storage.buffers[i]->id();
	}
	if (storage.image) key[kStorageImageBinding] = storage.image->sampled().id;
	std::lock_guard<std::mutex> lock(m_mutex);
	const auto [set, fresh] = acquire(m_kinds[format::SHADER_SET_STORAGE], key);
	if (!fresh) return set;
	std::array<VkDescriptorBufferInfo, kStorageBufferCount> buffers;
	std::array<VkWriteDescriptorSet, kStorageBufferCount + 1> writes;
	uint32_t count = 0;
	const auto add = [&, set = set](uint32_t binding, VkDescriptorType type) -> VkWriteDescriptorSet& {
		VkWriteDescriptorSet& write = writes[count++];
		write = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		write.dstSet = set;
		write.dstBinding = binding;
		write.descriptorCount = 1;
		write.descriptorType = type;
		return write;
	};
	for (uint32_t i = 0; i < kStorageBufferCount; i++) {
		if (!storage.buffers[i]) continue;
		buffers[i] = {storage.buffers[i]->handle(), 0, VK_WHOLE_SIZE};
		add(i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER).pBufferInfo = &buffers[i];
	}
	VkDescriptorImageInfo image{};
	if (storage.image) {
		image = {VK_NULL_HANDLE, storage.image->view(), VK_IMAGE_LAYOUT_GENERAL};
		add(kStorageImageBinding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE).pImageInfo = &image;
	}
	vkUpdateDescriptorSets(m_device->handle(), count, writes.data(), 0, nullptr);
	return set;
}

void VKDescriptors::beginFrame() {
	std::lock_guard<std::mutex> lock(m_mutex);
	m_frame++;
	if (m_frame % kKeepFrames != 0) return;
	for (Kind& kind : m_kinds) {
		for (auto it = kind.sets.begin(); it != kind.sets.end();) {
			if (it->second.lastFrame + kKeepFrames < m_frame) {
				kind.free.push_back(it->second.set);
				it = kind.sets.erase(it);
			} else {
				++it;
			}
		}
	}
}

}  // namespace bird::vk
