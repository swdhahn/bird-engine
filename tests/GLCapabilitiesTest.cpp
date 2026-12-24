#include <gtest/gtest.h>

#include <stdexcept>

#include "renders/opengl/GLCapabilities.h"

using bird::gl::chooseShaderTarget;
using bird::gl::GLApiFamily;
using bird::gl::GLCapabilities;
using bird::gl::GLContextInfo;
namespace format = bird::format;

namespace {

GLContextInfo context(GLApiFamily family, int major, int minor,
					  std::unordered_set<std::string> extensions = {}) {
	GLContextInfo info;
	info.family = family;
	info.major = major;
	info.minor = minor;
	info.extensions = std::move(extensions);
	return info;
}

}  // namespace

TEST(GLCapabilities, Desktop41HasCoreFeaturesButNoDebugOutput) {
	const auto caps =
		GLCapabilities::derive(context(GLApiFamily::Desktop, 4, 1));
	EXPECT_FALSE(caps.isEmbedded());
	EXPECT_TRUE(caps.depthClamp);
	EXPECT_TRUE(caps.srgbWriteControl);
	EXPECT_TRUE(caps.halfFloatRenderTargets);
	EXPECT_TRUE(caps.linearDepthFiltering);
	EXPECT_TRUE(caps.geometryShaders);
	EXPECT_TRUE(caps.tessellationShaders);
	EXPECT_FALSE(caps.debugOutput);
	EXPECT_FALSE(caps.gpuCulling);
	auto newest = GLCapabilities::derive(context(GLApiFamily::Desktop, 4, 6));
	EXPECT_TRUE(newest.debugOutput);
	EXPECT_TRUE(newest.gpuCulling);
	newest.disable("gpuCulling");
	EXPECT_FALSE(newest.gpuCulling);
	EXPECT_TRUE(caps.volumetricFog);
	newest.disable("volumetricFog");
	EXPECT_FALSE(newest.volumetricFog);
}

TEST(GLCapabilities, Es30BaselineNeedsExtensionsForOptionalFeatures) {
	const auto caps = GLCapabilities::derive(context(GLApiFamily::ES, 3, 0));
	EXPECT_TRUE(caps.isEmbedded());
	EXPECT_FALSE(caps.depthClamp);
	EXPECT_FALSE(caps.srgbWriteControl);
	EXPECT_FALSE(caps.halfFloatRenderTargets);
	EXPECT_FALSE(caps.linearDepthFiltering);
	EXPECT_FALSE(caps.geometryShaders);
	EXPECT_FALSE(caps.debugOutput);
	EXPECT_FALSE(caps.volumetricFog);

	const auto extended = GLCapabilities::derive(
		context(GLApiFamily::ES, 3, 0,
				{"GL_EXT_depth_clamp", "GL_EXT_color_buffer_half_float",
				 "GL_EXT_sRGB_write_control", "GL_KHR_debug"}));
	EXPECT_TRUE(extended.depthClamp);
	EXPECT_TRUE(extended.halfFloatRenderTargets);
	EXPECT_TRUE(extended.volumetricFog);
	EXPECT_TRUE(extended.srgbWriteControl);
	EXPECT_TRUE(extended.debugOutput);
}

TEST(GLCapabilities, Es32MakesHalfFloatTargetsAndStagesCore) {
	const auto caps = GLCapabilities::derive(context(GLApiFamily::ES, 3, 2));
	EXPECT_TRUE(caps.halfFloatRenderTargets);
	EXPECT_TRUE(caps.geometryShaders);
	EXPECT_TRUE(caps.tessellationShaders);
	EXPECT_TRUE(caps.debugOutput);
	EXPECT_FALSE(caps.depthClamp);	// still an extension in ES 3.2
}

TEST(GLCapabilities, WebGlNeverReportsDebugOutputOrExtraStages) {
	const auto caps = GLCapabilities::derive(context(
		GLApiFamily::WebGL, 3, 0,
		{"GL_KHR_debug", "GL_EXT_geometry_shader", "GL_EXT_color_buffer_float"}));
	EXPECT_FALSE(caps.debugOutput);
	EXPECT_FALSE(caps.geometryShaders);
	EXPECT_TRUE(caps.halfFloatRenderTargets);
}

TEST(GLCapabilities, MultiDrawIndirectNeedsDesktop43OrBothExtensions) {
	EXPECT_TRUE(GLCapabilities::derive(context(GLApiFamily::Desktop, 4, 3))
					.multiDrawIndirect);
	EXPECT_FALSE(GLCapabilities::derive(context(GLApiFamily::Desktop, 4, 1))
					 .multiDrawIndirect);
	// Base instances are core in 4.2; 4.1 also needs ARB_base_instance.
	EXPECT_TRUE(GLCapabilities::derive(
					context(GLApiFamily::Desktop, 4, 2, {"GL_ARB_multi_draw_indirect"}))
					.multiDrawIndirect);
	EXPECT_FALSE(GLCapabilities::derive(
					 context(GLApiFamily::Desktop, 4, 1, {"GL_ARB_multi_draw_indirect"}))
					 .multiDrawIndirect);
	EXPECT_TRUE(GLCapabilities::derive(
					context(GLApiFamily::Desktop, 4, 1,
							{"GL_ARB_multi_draw_indirect", "GL_ARB_base_instance"}))
					.multiDrawIndirect);
	// ES and WebGL builds have no entry point for it.
	EXPECT_FALSE(GLCapabilities::derive(
					 context(GLApiFamily::ES, 3, 2, {"GL_EXT_multi_draw_indirect"}))
					 .multiDrawIndirect);
	EXPECT_FALSE(GLCapabilities::derive(context(GLApiFamily::WebGL, 3, 0))
					 .multiDrawIndirect);
	auto caps = GLCapabilities::derive(context(GLApiFamily::Desktop, 4, 6));
	caps.disable("multiDrawIndirect");
	EXPECT_FALSE(caps.multiDrawIndirect);
}

TEST(GLCapabilities, DisableClearsNamedFlagsAndRejectsUnknownOnes) {
	auto caps = GLCapabilities::derive(context(GLApiFamily::Desktop, 4, 6));
	caps.disable("depthClamp,,halfFloatRenderTargets");
	EXPECT_FALSE(caps.depthClamp);
	EXPECT_FALSE(caps.halfFloatRenderTargets);
	EXPECT_TRUE(caps.srgbWriteControl);
	EXPECT_THROW(caps.disable("depthClamp,noSuchFlag"), std::invalid_argument);
}

TEST(GLCapabilities, ShaderTargetFollowsApiFamilyAndVersion) {
	EXPECT_EQ(chooseShaderTarget(
				  GLCapabilities::derive(context(GLApiFamily::Desktop, 4, 6))),
			  format::SHADER_TARGET_GLSL_460);
	EXPECT_EQ(chooseShaderTarget(
				  GLCapabilities::derive(context(GLApiFamily::Desktop, 4, 1))),
			  format::SHADER_TARGET_GLSL_410);
	EXPECT_EQ(chooseShaderTarget(
				  GLCapabilities::derive(context(GLApiFamily::ES, 3, 2))),
			  format::SHADER_TARGET_GLSL_ES_300);
	EXPECT_EQ(chooseShaderTarget(
				  GLCapabilities::derive(context(GLApiFamily::WebGL, 3, 0))),
			  format::SHADER_TARGET_GLSL_ES_300);
}
