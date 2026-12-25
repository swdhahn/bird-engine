#include <gtest/gtest.h>

#include <vector>

#include "renders/generic/DrawBatches.h"
#include "renders/generic/Material.h"

using namespace bird;

namespace {

// Batching never dereferences meshes, so distinct addresses suffice.
RenderItem item(Material& material, uintptr_t meshId) {
	RenderItem result;
	result.mesh = reinterpret_cast<Mesh*>(meshId * 16);
	result.material = &material;
	return result;
}

std::vector<uint32_t> counts(const DrawBatches& batches) {
	std::vector<uint32_t> result;
	uint32_t first = 0;
	for (const DrawBatch& batch : batches.batches()) {
		EXPECT_EQ(batch.first, first);
		first += batch.count;
		result.push_back(batch.count);
	}
	EXPECT_EQ(first, batches.order().size());
	return result;
}

}  // namespace

TEST(DrawBatches, JoinsEqualMeshesInOrderOfAppearance) {
	Material a;
	DrawBatches batches;
	batches.build({item(a, 9), item(a, 2), item(a, 9), item(a, 5), item(a, 2)},
			DrawGrouping::ByMaterial);
	EXPECT_EQ(counts(batches), (std::vector<uint32_t>{2, 2, 1}));
	EXPECT_EQ(batches.order(), (std::vector<uint32_t>{0, 2, 1, 4, 3}));
}

TEST(DrawBatches, MaterialsSeparateOnlyWhenTheyMatter) {
	Material a, b;
	const std::vector<RenderItem> items = {item(a, 1), item(b, 1), item(a, 1)};
	DrawBatches batches;
	batches.build(items, DrawGrouping::ByMaterial);
	EXPECT_EQ(counts(batches), (std::vector<uint32_t>{1, 1, 1}));
	batches.build(items, DrawGrouping::ByMesh);
	EXPECT_EQ(counts(batches), (std::vector<uint32_t>{3}));
}

TEST(DrawBatches, SkinnedItemsStayAlone) {
	Material a;
	const std::vector<Matrix3x4> palette(1);
	std::vector<RenderItem> items(4, item(a, 1));
	items[1].skinPalette = &palette;
	items[2].skinPalette = &palette;
	DrawBatches batches;
	batches.build(items, DrawGrouping::ByMesh);
	EXPECT_EQ(counts(batches), (std::vector<uint32_t>{2, 1, 1}));
	EXPECT_EQ(batches.order(), (std::vector<uint32_t>{0, 3, 1, 2}));
}

TEST(DrawBatches, RebuildingForgetsEarlierItems) {
	Material a;
	DrawBatches batches;
	batches.build({item(a, 1), item(a, 1)}, DrawGrouping::ByMesh);
	batches.build({}, DrawGrouping::ByMesh);
	EXPECT_TRUE(batches.batches().empty());
	EXPECT_TRUE(batches.order().empty());
}
