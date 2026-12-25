#include <gtest/gtest.h>

#include <limits>

#include "renders/generic/RenderScale.h"

using bird::render_scale::TargetSize;
using bird::render_scale::targetSize;

TEST(RenderScaleTest, ScalesBothSides) {
	EXPECT_TRUE((targetSize(1280, 720, 1.0f, 16384) == TargetSize{1280, 720}));
	EXPECT_TRUE((targetSize(1280, 720, 1.5f, 16384) == TargetSize{1920, 1080}));
	EXPECT_TRUE((targetSize(1280, 720, 2.0f, 16384) == TargetSize{2560, 1440}));
}

TEST(RenderScaleTest, ClampsTheScale) {
	EXPECT_TRUE((targetSize(1280, 720, 0.25f, 16384) == TargetSize{1280, 720}));
	EXPECT_TRUE((targetSize(1280, 720, 9.0f, 16384) == TargetSize{2560, 1440}));
	const float nan = std::numeric_limits<float>::quiet_NaN();
	EXPECT_TRUE((targetSize(1280, 720, nan, 16384) == TargetSize{1280, 720}));
}

TEST(RenderScaleTest, StaysWithinTheTextureLimitAndKeepsTheAspect) {
	EXPECT_TRUE((targetSize(3000, 1500, 2.0f, 4096) == TargetSize{4096, 2048}));
	EXPECT_TRUE((targetSize(3000, 1500, 2.0f, 2048) == TargetSize{3000, 1500}));
}

TEST(RenderScaleTest, FixedHeightFollowsTheAspect) {
	using bird::render_scale::targetSizeForHeight;
	EXPECT_TRUE((targetSizeForHeight(2560, 1440, 1080, 16384) == TargetSize{1920, 1080}));
	EXPECT_TRUE((targetSizeForHeight(1280, 720, 1080, 16384) == TargetSize{1920, 1080}));
	EXPECT_TRUE((targetSizeForHeight(640, 360, 1080, 16384) == TargetSize{1280, 720}));
	EXPECT_TRUE((targetSizeForHeight(2560, 1440, 1080, 1024) == TargetSize{1024, 576}));
	EXPECT_TRUE((targetSizeForHeight(0, 0, 1080, 4096) == TargetSize{2, 2}));
}

TEST(RenderScaleTest, NeverReturnsAnEmptyTarget) {
	EXPECT_TRUE((targetSize(0, 0, 1.0f, 4096) == TargetSize{1, 1}));
}
