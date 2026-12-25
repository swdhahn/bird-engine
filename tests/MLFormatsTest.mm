#include <gtest/gtest.h>

#include <stdexcept>

#include "renders/metal/MLFormats.h"
#include "renders/metal/MLShader.h"

using namespace bird;
using namespace bird::metal;

TEST(MLFormats, WidensWhatAppleGpusLack) {
	const MLPixelLayout rgb = pixelLayout(FORMAT_8RGB);
	EXPECT_EQ(rgb.format, MTLPixelFormatRGBA8Unorm);
	EXPECT_EQ(rgb.bytesPerPixel, 4u);
	EXPECT_EQ(rgb.expandFrom, 3u);
	EXPECT_EQ(pixelLayout(FORMAT_8RGBA | FORMAT_SRGB).format, MTLPixelFormatRGBA8Unorm_sRGB);
	EXPECT_EQ(pixelLayout(FORMAT_8RGBA).expandFrom, 0u);
}

TEST(MLFormats, ReadsGrayAsColor) {
	const MLPixelLayout gray = pixelLayout(FORMAT_8G);
	EXPECT_EQ(gray.format, MTLPixelFormatR8Unorm);
	EXPECT_TRUE(gray.swizzled);
	EXPECT_EQ(gray.swizzle.blue, MTLTextureSwizzleRed);
	EXPECT_EQ(gray.swizzle.alpha, MTLTextureSwizzleOne);
	const MLPixelLayout grayAlpha = pixelLayout(FORMAT_8GA);
	EXPECT_EQ(grayAlpha.format, MTLPixelFormatRG8Unorm);
	EXPECT_EQ(grayAlpha.swizzle.alpha, MTLTextureSwizzleGreen);
	// Alpha is linear even when the color is not.
	EXPECT_EQ(pixelLayout(FORMAT_8GA | FORMAT_SRGB).expandFrom, 2u);
}

TEST(MLFormats, RejectsAMissingFormat) {
	EXPECT_THROW(pixelLayout(0), std::invalid_argument);
}

TEST(MLPipelineKey, EveryFieldDistinguishesPipelines) {
	const MLPipelineKey base;
	std::vector<MLPipelineKey> keys(8, base);
	keys[1].vertices[3].format = MTLVertexFormatFloat3;
	keys[2].vertices[3].stride = 12;
	keys[3].vertices[3].perInstance = true;
	keys[4].colors[1] = MTLPixelFormatRGBA16Float;
	keys[5].depth = MTLPixelFormatDepth32Float;
	keys[6].blend = MLBlend::Alpha;
	keys[7].opaque = true;
	const MLPipelineKeyHash hash;
	for (size_t i = 0; i < keys.size(); i++) {
		for (size_t j = 0; j < keys.size(); j++) {
			EXPECT_EQ(keys[i] == keys[j], i == j) << i << " and " << j;
			EXPECT_EQ(hash(keys[i]) == hash(keys[j]), i == j) << i << " and " << j;
		}
	}
}
