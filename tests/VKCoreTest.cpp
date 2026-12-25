#include <gtest/gtest.h>

#include <set>
#include <unordered_set>
#include <vector>

#include "renders/vulkan/VKDeletionQueue.h"
#include "renders/vulkan/VKMemory.h"
#include "renders/vulkan/VKPipelineCache.h"

using namespace bird::vk;

TEST(VKRingAllocator, AlignsAndRefusesWhatDoesNotFit) {
	VKRingAllocator ring(256);
	EXPECT_EQ(ring.allocate(10, 16), 0u);
	EXPECT_EQ(ring.allocate(10, 16), 16u);
	EXPECT_EQ(ring.allocate(1, 1), 26u);
	EXPECT_EQ(ring.allocate(1, 128), 128u);
	EXPECT_FALSE(ring.allocate(128, 1));
	EXPECT_EQ(ring.allocate(127, 1), 129u) << "a refusal takes nothing";
	EXPECT_FALSE(ring.allocate(1, 1));
	EXPECT_EQ(ring.allocate(0, 256), 256u);
	ring.reset();
	EXPECT_EQ(ring.allocate(256, 64), 0u);
	EXPECT_FALSE(ring.allocate(~uint64_t{0}, 1)) << "sizes must not wrap around";
}

TEST(VKDeletionQueue, DestroysInOrderOnceTheGpuIsDone) {
	VKDeletionQueue queue;
	std::vector<int> destroyed;
	queue.push(1, [&] { destroyed.push_back(1); });
	queue.push(3, [&] { destroyed.push_back(2); });
	queue.push(3, [&] { destroyed.push_back(3); });
	queue.push(4, [&] { destroyed.push_back(4); });
	queue.collect(0);
	EXPECT_TRUE(destroyed.empty());
	queue.collect(2);
	EXPECT_EQ(destroyed, (std::vector<int>{1}));
	queue.collect(3);
	EXPECT_EQ(destroyed, (std::vector<int>{1, 2, 3}));
	EXPECT_EQ(queue.size(), 1u);
}

TEST(VKDeletionQueue, DestroyingMayRetireMore) {
	VKDeletionQueue queue;
	bool inner = false;
	queue.push(1, [&] { queue.push(1, [&] { inner = true; }); });
	queue.collect(1);
	EXPECT_TRUE(inner);
	EXPECT_EQ(queue.size(), 0u);
}

TEST(VKRenderState, PacksEveryStateDifferently) {
	std::set<uint32_t> packed;
	size_t states = 0;
	for (const VKBlend blend : {VKBlend::None, VKBlend::Alpha, VKBlend::AdditiveAlpha,
				 VKBlend::Additive, VKBlend::Fog}) {
		for (const VKCull cull : {VKCull::None, VKCull::Back, VKCull::Front}) {
			for (const VKDepthFunc depthFunc : {VKDepthFunc::Less, VKDepthFunc::LessEqual,
						 VKDepthFunc::Greater, VKDepthFunc::Always}) {
				for (uint32_t bits = 0; bits < 32; bits++) {
					VKRenderState state;
					state.blend = blend;
					state.cull = cull;
					state.depthFunc = depthFunc;
					state.topology = bits & 1 ? VKTopology::Lines : VKTopology::Triangles;
					state.depthTest = bits & 2;
					state.depthWrite = bits & 4;
					state.depthClamp = bits & 8;
					state.depthBias = bits & 16;
					packed.insert(state.packed());
					states++;
				}
			}
		}
	}
	EXPECT_EQ(packed.size(), states);
}

TEST(VKPipelineKey, DependsOnEverythingAPipelineIsMadeOf) {
	VKTargetFormats targets;
	targets.colorCount = 2;
	targets.colors = {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R16G16B16A16_SFLOAT};
	targets.depth = VK_FORMAT_D32_SFLOAT;
	const VKRenderState state;
	const VKPipelineKey key(1, 2, state, targets);
	EXPECT_TRUE(key == VKPipelineKey(1, 2, state, targets));
	EXPECT_EQ(VKPipelineKeyHash()(key), VKPipelineKeyHash()(VKPipelineKey(1, 2, state, targets)));

	std::vector<VKPipelineKey> others = {
			VKPipelineKey(2, 2, state, targets), VKPipelineKey(1, 1, state, targets)};
	VKRenderState writes;
	writes.depthWrite = true;
	others.emplace_back(1, 2, writes, targets);
	VKTargetFormats changed = targets;
	std::swap(changed.colors[0], changed.colors[1]);
	others.emplace_back(1, 2, state, changed);
	changed = targets;
	changed.colorCount = 1;
	others.emplace_back(1, 2, state, changed);
	changed = targets;
	changed.depth = VK_FORMAT_UNDEFINED;
	others.emplace_back(1, 2, state, changed);
	for (const VKPipelineKey& other : others) EXPECT_FALSE(key == other);
}

TEST(VKPipelineKey, HashSpreadsNeighboringKeys) {
	std::unordered_set<size_t> hashes;
	const VKTargetFormats targets;
	for (uint64_t shader = 1; shader <= 40; shader++) {
		for (uint64_t layout = 1; layout <= 40; layout++) {
			hashes.insert(VKPipelineKeyHash()(VKPipelineKey(shader, layout, {}, targets)));
		}
	}
	EXPECT_EQ(hashes.size(), 1600u);
}
