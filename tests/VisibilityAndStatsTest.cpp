#include <gtest/gtest.h>

#include <memory>

#include "renders/generic/FrameStats.h"
#include "scene/Scene.h"
#include "scene/WorldObject.h"

using namespace bird;

TEST(Visibility, HidingASceneHidesEverythingInIt) {
	Scene root;
	root.init(nullptr);
	auto level = std::make_unique<Scene>();
	Scene* levelPtr = level.get();
	root.addChild(std::move(level));
	auto prop = std::make_unique<WorldObject>();
	WorldObject* propPtr = prop.get();
	levelPtr->addChild(std::move(prop));

	EXPECT_TRUE(propPtr->isVisibleInHierarchy());
	levelPtr->setVisible(false);
	EXPECT_TRUE(propPtr->isVisible());	// its own flag is untouched
	EXPECT_FALSE(propPtr->isVisibleInHierarchy());
	EXPECT_TRUE(propPtr->isInitiated());  // still live: hiding is not removal
	levelPtr->setVisible(true);
	propPtr->setVisible(false);
	EXPECT_FALSE(propPtr->isVisibleInHierarchy());
	EXPECT_TRUE(levelPtr->isVisibleInHierarchy());
}

TEST(FrameStats, CountsDrawsPerCategoryAndResetsEachFrame) {
	frame_stats::beginFrame();
	frame_stats::recordDraw(100);
	frame_stats::setCategory(DrawCategory::Shadow);
	frame_stats::recordDraw(100);
	frame_stats::recordDraw(50);
	frame_stats::setCategory(DrawCategory::Interface);
	frame_stats::recordDraw(4);
	const FrameStats& stats = frame_stats::current();
	EXPECT_EQ(stats.drawCalls, 4u);
	EXPECT_EQ(stats.triangles, 254u);
	EXPECT_EQ(stats.shadowDrawCalls, 2u);
	EXPECT_EQ(stats.interfaceDrawCalls, 1u);
	frame_stats::beginFrame();
	EXPECT_EQ(frame_stats::current().drawCalls, 0u);
	frame_stats::recordDraw(1);	 // category resets to Scene
	EXPECT_EQ(frame_stats::current().shadowDrawCalls, 0u);
}
