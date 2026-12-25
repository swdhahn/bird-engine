#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "FogTestRenderer.h"

using namespace bird;

namespace {

constexpr uint32_t kWidth = FogTestRenderer::kWidth;
constexpr uint32_t kHeight = FogTestRenderer::kHeight;
constexpr float kFov = FogTestRenderer::kFov;
constexpr float kSky = FogTestView::kSky;
/** Frames after which the volumetric grid has settled. */
constexpr int kSettled = 120;

using View = FogTestView;

View foggyView(VolumetricFogMode mode) {
	View view;
	view.environment.fogEnabled = true;
	view.environment.fogColor = Vector3(0.0f);	// the wall's share alone remains
	view.environment.fogDensity = 0.004f;
	view.environment.fogHeightDensity = 0.02f;
	view.environment.fogHeight = 3.0f;
	view.environment.fogHeightFalloff = 6.0f;
	view.environment.volumetricFogMode = mode;
	return view;
}

LightSnapshot sun() {
	LightSnapshot light;
	light.type = LightType::Directional;
	light.direction = glm::normalize(Vector3(0.3f, -1.0f, 0.4f));
	light.intensity = 3.0f;
	light.castsShadows = true;
	return light;
}

float brightness(const Vector4& pixel) {
	return (pixel.x + pixel.y + pixel.z) / 3.0f;
}

/** What each renderer must make of the same views. */
class FogOnScreen : public testing::TestWithParam<const char*> {
   protected:
	void SetUp() override {
		try {
			m_renderer = createFogTestRenderer(GetParam());
		} catch (const RendererUnavailable& reason) {
			GTEST_SKIP() << reason.what();
		}
	}
	static Vector4 center(const std::vector<Vector4>& pixels) {
		return FogTestRenderer::center(pixels);
	}

	std::unique_ptr<FogTestRenderer> m_renderer;
};

}  // namespace

TEST_P(FogOnScreen, DisabledFogLeavesTheImageAlone) {
	View view = foggyView(VolumetricFogMode::On);
	view.environment.fogEnabled = false;
	for (const Vector4& pixel : m_renderer->draw(view, 2)) ASSERT_EQ(pixel, Vector4(1.0f));
}

TEST_P(FogOnScreen, SimpleFogFollowsTheFormula) {
	const View reference = foggyView(VolumetricFogMode::Off);
	const FogUBOData fog = fog::resolve(reference.environment, {}, {});
	float previous = 1.0f;
	for (const float depth : {2.0f, 20.0f, 100.0f, 300.0f}) {
		View view = reference;
		view.depth = depth;
		const std::vector<Vector4> pixels = m_renderer->draw(view, 1);
		for (const uint32_t y : {0u, 20u, 63u}) {
			const Vector3 ray(
					0.0f, ((y + 0.5f) / kHeight * 2.0f - 1.0f) * std::tan(kFov / 2), -1.0f);
			const float range = depth * glm::length(ray);
			const float expected = std::exp(
					-fog::opticalDepth(fog, view.camera.y, glm::normalize(ray).y, 0.0f, range));
			EXPECT_NEAR(pixels[kWidth * y + kWidth / 2].x, expected, 0.01f)
					<< depth << " row " << y;
		}
		EXPECT_LT(center(pixels).x, previous);
		previous = center(pixels).x;
	}
}

TEST_P(FogOnScreen, VolumetricFogAgreesWithSimpleFogEverywhere) {
	// 127.5 and 128.5 lie on either side of the grid's end.
	for (const float depth : {1.0f, 10.0f, 60.0f, 127.5f, 128.5f, 400.0f, kSky}) {
		View simple = foggyView(VolumetricFogMode::Off);
		simple.depth = depth;
		simple.environment.fogColor = Vector3(0.2f, 0.5f, 0.8f);
		simple.lights = {sun()};
		simple.lights[0].castsShadows = false;
		View volumetric = simple;
		volumetric.environment.volumetricFogMode = VolumetricFogMode::On;
		const std::vector<Vector4> expected = m_renderer->draw(simple, 1);
		const std::vector<Vector4> actual = m_renderer->draw(volumetric, kSettled);
		float worst = 0.0f;
		for (size_t i = 0; i < expected.size(); i++) {
			worst = std::max(worst, glm::length(Vector3(expected[i] - actual[i])));
		}
		EXPECT_LT(worst, 0.03f) << "depth " << depth;
	}
}

TEST_P(FogOnScreen, ShadowsDarkenTheFog) {
	View view = foggyView(VolumetricFogMode::On);
	view.environment.fogDensity = 0.03f;
	view.lights = {sun()};
	const float lit = brightness(center(m_renderer->draw(view, kSettled)));
	view.occluded = true;
	const float shadowed = brightness(center(m_renderer->draw(view, kSettled)));
	view.lights.clear();
	const float unlit = brightness(center(m_renderer->draw(view, kSettled)));
	EXPECT_GT(lit, shadowed + 0.05f);
	EXPECT_NEAR(shadowed, unlit, 0.01f);
}

TEST_P(FogOnScreen, LampsGlow) {
	View view = foggyView(VolumetricFogMode::On);
	const std::vector<Vector4> dark = m_renderer->draw(view, kSettled);
	LightSnapshot lamp;
	lamp.position = view.camera + Vector3(0.0f, 0.0f, -12.0f);
	lamp.range = 6.0f;
	lamp.intensity = 40.0f;
	view.lights = {lamp};
	const std::vector<Vector4> glowing = m_renderer->draw(view, kSettled);
	EXPECT_GT(center(glowing).x, center(dark).x + 0.1f);
	EXPECT_NEAR(glowing[0].x, dark[0].x, 0.01f) << "beyond the lamp's range";
}

TEST_P(FogOnScreen, LocalVolumesNeedNoOtherFog) {
	View view = foggyView(VolumetricFogMode::On);
	view.environment.fogDensity = 0.0f;
	view.environment.fogHeightDensity = 0.0f;
	fog::VolumeSnapshot ball;
	ball.position = view.camera + Vector3(0.0f, 0.0f, -20.0f);
	ball.halfSize = Vector3(4.0f);
	ball.density = 1.0f;
	ball.edgeSoftness = 0.5f;
	ball.sphere = true;
	view.volumes = {ball};
	const std::vector<Vector4> behind = m_renderer->draw(view, kSettled);
	EXPECT_LT(center(behind).x, 0.02f);
	EXPECT_NEAR(behind[0].x, 1.0f, 0.001f);
	view.depth = 10.0f;	 // the wall now stands before the ball
	EXPECT_NEAR(center(m_renderer->draw(view, kSettled)).x, 1.0f, 0.001f);
}

TEST_P(FogOnScreen, TheSkyKeepsItsShare) {
	View view = foggyView(VolumetricFogMode::Off);
	view.depth = kSky;
	view.environment.fogSkyAmount = 0.0f;
	const float clear = center(m_renderer->draw(view, 1)).x;
	view.environment.fogSkyAmount = 1.0f;
	const float covered = center(m_renderer->draw(view, 1)).x;
	const FogUBOData fog = fog::resolve(view.environment, {}, {});
	const float rise = std::tan(kFov / 2) / kHeight;  // the pixel looks up by half its height
	const float near = std::exp(-fog::opticalDepth(fog, view.camera.y, rise, 0.0f, fog.grid.x));
	EXPECT_NEAR(clear, near, 0.01f) << "fog within volumetricFogDistance always counts";
	EXPECT_LT(covered, 0.01f);
	view.environment.fogMaxOpacity = 0.7f;
	EXPECT_NEAR(center(m_renderer->draw(view, 1)).x, 0.3f, 0.01f);
}

TEST_P(FogOnScreen, HistorySurvivesAMoveOfTheRenderOrigin) {
	View view = foggyView(VolumetricFogMode::On);
	view.environment.volumetricFogNoise = 1.0f;
	view.environment.windStrength = 0.0f;
	view.camera.x = 2047.0f;
	const std::vector<Vector4> before = m_renderer->draw(view, kSettled);
	view.origin.x = 2048.0;
	view.camera.x -= 2048.0f;
	const std::vector<Vector4> after = m_renderer->draw(view, 1);
	float worst = 0.0f;
	for (size_t i = 0; i < before.size(); i++) {
		worst = std::max(worst, std::abs(before[i].x - after[i].x));
	}
	EXPECT_LT(worst, 0.02f);
}

TEST_P(FogOnScreen, SettledFogDoesNotFlicker) {
	View view = foggyView(VolumetricFogMode::On);
	view.environment.volumetricFogNoise = 1.0f;
	view.environment.windStrength = 0.0f;
	LightSnapshot lamp;
	lamp.position = view.camera + Vector3(1.0f, 0.0f, -12.0f);
	lamp.range = 8.0f;
	lamp.intensity = 20.0f;
	view.lights = {sun(), lamp};
	std::vector<Vector4> previous = m_renderer->draw(view, kSettled);
	float worst = 0.0f;
	for (int frame = 0; frame < 20; frame++) {
		const std::vector<Vector4> next = m_renderer->draw(view, 1);
		for (size_t i = 0; i < next.size(); i++) {
			worst = std::max(worst, std::abs(next[i].x - previous[i].x) / next[i].x);
		}
		previous = next;
	}
	EXPECT_LT(worst, 0.02f);
}

#ifdef BIRD_TEST_VULKAN
INSTANTIATE_TEST_SUITE_P(Renderers, FogOnScreen, testing::Values("OpenGL", "Vulkan"),
		[](const auto& info) { return std::string(info.param); });
#else
INSTANTIATE_TEST_SUITE_P(Renderers, FogOnScreen, testing::Values("OpenGL"),
		[](const auto& info) { return std::string(info.param); });
#endif
