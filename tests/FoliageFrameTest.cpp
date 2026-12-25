#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include "foliage/FoliageCullBatch.h"
#include "foliage/FoliageFrame.h"
#include "foliage/FoliageSystem.h"

using namespace bird;
using namespace bird::foliage;

namespace {

FoliageDraw drawOf(uint32_t firstInstance, uint32_t instanceCount) {
	FoliageDraw draw;
	draw.firstInstance = firstInstance;
	draw.instanceCount = instanceCount;
	return draw;
}

}  // namespace

TEST(FoliageCullBatch, SplitsDrawsIntoWorkgroups) {
	const std::vector<FoliageDraw> draws = {drawOf(100, 130), drawOf(1000, 64), drawOf(7, 1)};
	CullRun run;
	run.draws = draws.data();
	run.drawCount = draws.size();
	run.indexCounts = {30, 60};
	CullBatch batch;
	EXPECT_EQ(batch.add(run), 0u);
	ASSERT_EQ(batch.groupCount(0), 5u);
	const std::vector<std::pair<uint32_t, uint32_t>> expected = {
			{100, 64}, {164, 64}, {228, 2}, {1000, 64}, {7, 1}};
	for (size_t i = 0; i < expected.size(); i++) {
		EXPECT_EQ(batch.segments()[i].first, expected[i].first);
		EXPECT_EQ(batch.segments()[i].count, expected[i].second);
	}
	EXPECT_EQ(batch.visibleCapacity(), 195u);
	ASSERT_EQ(batch.commands().size(), 2u);
	EXPECT_EQ(batch.commands()[1].count, 60u);
	EXPECT_EQ(batch.commands()[1].instanceCount, 0u) << "the GPU counts the survivors";
}

TEST(FoliageCullBatch, RunsFollowEachOtherWithoutOverlap) {
	const FoliageDraw first = drawOf(0, 65);
	const FoliageDraw second = drawOf(65, 10);
	CullRun run;
	run.draws = &first;
	run.drawCount = 1;
	run.indexCounts = {3, 3, 3};
	CullBatch batch;
	batch.add(run);
	run.draws = &second;
	EXPECT_EQ(batch.add(run), 1u);
	EXPECT_EQ(batch.runs()[1].firstSegment, 2u);
	EXPECT_EQ(batch.runs()[1].firstVisible, 65u);
	EXPECT_EQ(batch.runs()[1].firstCommand, 3u);
	EXPECT_EQ(batch.runs()[1].commandCount, 3u);
	batch.place(10, 20, 30);
	EXPECT_EQ(batch.runs()[0].firstSegment, 10u);
	EXPECT_EQ(batch.runs()[1].firstVisible, 85u);
	EXPECT_EQ(batch.runs()[1].firstCommand, 33u);
	batch.clear();
	EXPECT_EQ(batch.add(run), 0u);
	EXPECT_EQ(batch.runs()[0].firstVisible, 0u);
}

TEST(FoliageCullBatch, RefusesRunsThatDrawNothing) {
	const FoliageDraw draw = drawOf(0, 1);
	CullBatch batch;
	CullRun run;
	run.indexCounts = {3};
	EXPECT_THROW(batch.add(run), std::invalid_argument);
	run.draws = &draw;
	run.drawCount = 1;
	run.indexCounts.clear();
	EXPECT_THROW(batch.add(run), std::invalid_argument);
}

TEST(FoliageTrampleRegion, SleepsUntilASystemWantsIt) {
	FoliageSystem system;
	TrampleRegion region;
	FoliageFrameInfo frame;
	EXPECT_FALSE(region.advance({}, frame));
	EXPECT_FALSE(region.advance({&system}, frame));
	EXPECT_EQ(region.region().w, 0.0f);
	system.setTrampleEnabled(true);
	EXPECT_TRUE(region.advance({&system}, frame));
	EXPECT_EQ(region.region().w, 1.0f);
	EXPECT_GE(region.updateConstants().shift.x, 1.0f) << "the first map starts empty";
}

TEST(FoliageTrampleRegion, MovesByWholeTexels) {
	FoliageSystem system;
	system.setTrampleEnabled(true);
	TrampleRegion region;
	FoliageFrameInfo frame;
	region.advance({&system}, frame);
	const float texel = system.getTrampleExtent() / TrampleRegion::kResolution;
	frame.cameraPosition = Vector3(3.4f * texel, 9.0f, -1.6f * texel);
	region.advance({&system}, frame);
	const Vector4 shift = region.updateConstants().shift * float(TrampleRegion::kResolution);
	EXPECT_NEAR(shift.x, 3.0f, 1e-3f);
	EXPECT_NEAR(shift.y, -2.0f, 1e-3f);
}

TEST(FoliageTrampleRegion, KeepsItsPlaceWhenTheRenderOriginMoves) {
	FoliageSystem system;
	system.setTrampleEnabled(true);
	TrampleRegion region;
	FoliageFrameInfo frame;
	frame.cameraPosition = Vector3(2050.0f, 0.0f, 0.0f);
	region.advance({&system}, frame);
	frame.renderOrigin.x = 2048.0;
	frame.cameraPosition.x -= 2048.0f;
	region.advance({&system}, frame);
	EXPECT_NEAR(region.updateConstants().shift.x, 0.0f, 1e-5f);
	EXPECT_NEAR(region.updateConstants().shift.y, 0.0f, 1e-5f);
}
