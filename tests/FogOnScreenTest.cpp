#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "GLTestContext.h"
#include "renders/GraphicsPipeline.h"
#include "renders/generic/Fog.h"
#include "renders/generic/ShadowPlanner.h"
#include "renders/opengl/GLCapabilities.h"
#include "renders/opengl/GLSkinning.h"
#include "renders/opengl/passes/GLFogPass.h"
#include "renders/opengl/passes/GLShadowPass.h"
#include "util/ResourceManager.h"

using namespace bird;

namespace {

constexpr uint32_t kWidth = 96;
constexpr uint32_t kHeight = 64;
constexpr float kNear = 0.1f;
constexpr float kFar = 4000.0f;
constexpr float kFov = 1.0f;
constexpr float kAspect = static_cast<float>(kWidth) / kHeight;
/** Frames after which the volumetric grid has settled. */
constexpr int kSettled = 120;
constexpr float kSky = 0.0f;

/** Supplies the shared fullscreen quad without a window of its own. */
class QuadPipeline : public GraphicsPipeline {
   public:
	QuadPipeline() : GraphicsPipeline(GRAPHICS_PIPELINE_OPENGL) {
		initializeGraphicSpecifics();
	}
	void init() override {}
	void cleanUp() override {}
	void renderRootScene(Scene*) override {}
	std::string getName() const override {
		return "quad";
	}
};

/** What the camera sees: a white wall at one depth, or the sky, behind fog. */
struct View {
	WorldEnvironment environment;
	std::vector<LightSnapshot> lights;
	std::vector<fog::VolumeSnapshot> volumes;
	/** View depth of the wall in meters, or kSky. */
	float depth = 50.0f;
	Vector3 camera{0.0f, 6.0f, 0.0f};
	WorldVector3 origin{0.0};
	/** Every directional shadow map reports an occluder. */
	bool occluded = false;
};

class Renderer {
   public:
	Renderer()
		: m_targets(kWidth, kHeight, nullptr),
		  m_shadows(prepared(), ShadowSettings{512, 512}, m_skinning),
		  m_fog(m_resources),
		  m_global(block<GlobalUBOData>(UBO_BINDING_GLOBAL)),
		  m_lights(block<LightsUBOData>(UBO_BINDING_LIGHTS)) {}

	/** Draws the view repeatedly and returns the last image, bottom row first. */
	std::vector<Vector4> draw(View view, int frames) {
		const Matrix4 projection = glm::perspective(kFov, kAspect, kNear, kFar);
		const Matrix4 camera = glm::translate(Matrix4(1.0f), view.camera);
		GlobalUBOData global{};
		global.perspective = projection;
		global.view = glm::inverse(camera);
		global.viewPos = Vector4(view.camera, 1.0f);
		global.inverseProjection = glm::inverse(projection);
		global.inverseView = camera;
		global.screenSize = Vector4(kWidth, kHeight, 1.0f / kWidth, 1.0f / kHeight);
		m_global->update(&global, 1, 0);
		m_global->bindToBindingPoint();

		FogFrame frame{view, projection * global.view};
		for (int i = 0; i < frames; i++) drawFrame(frame, camera);

		std::vector<Vector4> pixels(kWidth * kHeight);
		m_targets.hdr().bindForDrawing();
		glReadPixels(0, 0, kWidth, kHeight, GL_RGBA, GL_FLOAT, pixels.data());
		EXPECT_EQ(glGetError(), static_cast<GLenum>(GL_NO_ERROR));
		for (const Vector4& pixel : pixels) {
			EXPECT_TRUE(std::isfinite(pixel.x + pixel.y + pixel.z));
		}
		return pixels;
	}

	/** Pixel at the middle of the image. */
	static Vector4 center(const std::vector<Vector4>& pixels) {
		return pixels[kWidth * (kHeight / 2) + kWidth / 2];
	}

   private:
	struct FogFrame {
		View& view;
		Matrix4 viewProjection;
	};

	ResourceManager& prepared() {
		m_resources.init();
		return m_resources;
	}

	template <typename Block>
	static std::unique_ptr<Buffer<Block>> block(uint32_t binding) {
		return BufferBuilder<Block>(BUFFER_UNIFORM | BUFFER_STAGED | BUFFER_DYNAMIC)
				.data(std::make_unique<Block[]>(1), 1)
				.bindingPoint(binding)
				.build();
	}

	void drawFrame(FogFrame& frame, const Matrix4& camera) {
		View& view = frame.view;
		const Frustum frustum = Frustum::fromViewProjection(frame.viewProjection);
		ShadowCameraInfo shadowCamera;
		shadowCamera.inverseView = camera;
		shadowCamera.position = view.camera;
		shadowCamera.fovY = kFov;
		shadowCamera.aspect = kAspect;
		shadowCamera.nearPlane = kNear;
		shadowCamera.shadowDistance = view.environment.shadowDistance;
		const ShadowPlan plan =
				planShadows(view.lights, shadowCamera, frustum, m_shadows.settings());
		m_shadows.execute(plan, {}, m_state, [&](const ShadowView&) {
			glClearDepth(view.occluded ? 0.0 : 1.0);
			glClear(GL_DEPTH_BUFFER_BIT);
			glClearDepth(1.0);
		});
		m_shadows.bindForSampling();
		std::vector<size_t> all(view.lights.size());
		for (size_t i = 0; i < all.size(); i++) all[i] = i;
		LightsUBOData lights = buildLightsBlock(view.lights, all);
		m_lights->update(&lights, 1, 0);
		m_lights->bindToBindingPoint();

		m_state.setDepthWrite(true);
		m_targets.gBuffer().bindForDrawing();
		const double depth =
				view.depth == kSky ? 1.0 : (kFar / (kFar - kNear)) * (1.0 - kNear / view.depth);
		glClearDepth(depth);
		glClear(GL_DEPTH_BUFFER_BIT);
		glClearDepth(1.0);
		m_targets.hdr().bindForDrawing();
		glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);

		gl::FogFrameInfo info;
		info.viewProjection = frame.viewProjection;
		info.cameraPosition = view.camera;
		info.renderOrigin = view.origin;
		info.frustum = frustum;
		info.deltaSeconds = 1.0f / 60.0f;
		m_fog.prepare(view.environment, view.lights, view.volumes, info, m_state);
		m_fog.execute(m_targets, m_state);
	}

	QuadPipeline m_quad;
	ResourceManager m_resources;
	gl::GLRenderState m_state;
	gl::GLRenderTargets m_targets;
	gl::GLSkinningBlock m_skinning;
	gl::GLShadowPass m_shadows;
	gl::GLFogPass m_fog;
	std::unique_ptr<Buffer<GlobalUBOData>> m_global;
	std::unique_ptr<Buffer<LightsUBOData>> m_lights;
};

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

#define REQUIRE_CONTEXT(context)                                                        \
	if (!context.available()) GTEST_SKIP() << "no OpenGL context: " << context.error(); \
	if (!gl::GLCapabilities::current().volumetricFog) GTEST_SKIP() << "no 3D targets"

}  // namespace

TEST(FogOnScreen, DisabledFogLeavesTheImageAlone) {
	const GLTestContext context;
	REQUIRE_CONTEXT(context);
	Renderer renderer;
	View view = foggyView(VolumetricFogMode::On);
	view.environment.fogEnabled = false;
	for (const Vector4& pixel : renderer.draw(view, 2)) ASSERT_EQ(pixel, Vector4(1.0f));
}

TEST(FogOnScreen, SimpleFogFollowsTheFormula) {
	const GLTestContext context;
	REQUIRE_CONTEXT(context);
	Renderer renderer;
	const View reference = foggyView(VolumetricFogMode::Off);
	const FogUBOData fog = fog::resolve(reference.environment, {}, {});
	float previous = 1.0f;
	for (const float depth : {2.0f, 20.0f, 100.0f, 300.0f}) {
		View view = reference;
		view.depth = depth;
		const std::vector<Vector4> pixels = renderer.draw(view, 1);
		for (const uint32_t y : {0u, 20u, 63u}) {
			const Vector3 ray(
					0.0f, ((y + 0.5f) / kHeight * 2.0f - 1.0f) * std::tan(kFov / 2), -1.0f);
			const float range = depth * glm::length(ray);
			const float expected = std::exp(
					-fog::opticalDepth(fog, view.camera.y, glm::normalize(ray).y, 0.0f, range));
			EXPECT_NEAR(pixels[kWidth * y + kWidth / 2].x, expected, 0.01f)
					<< depth << " row " << y;
		}
		EXPECT_LT(Renderer::center(pixels).x, previous);
		previous = Renderer::center(pixels).x;
	}
}

TEST(FogOnScreen, VolumetricFogAgreesWithSimpleFogEverywhere) {
	const GLTestContext context;
	REQUIRE_CONTEXT(context);
	Renderer renderer;
	// 127.5 and 128.5 lie on either side of the grid's end.
	for (const float depth : {1.0f, 10.0f, 60.0f, 127.5f, 128.5f, 400.0f, kSky}) {
		View simple = foggyView(VolumetricFogMode::Off);
		simple.depth = depth;
		simple.environment.fogColor = Vector3(0.2f, 0.5f, 0.8f);
		simple.lights = {sun()};
		simple.lights[0].castsShadows = false;
		View volumetric = simple;
		volumetric.environment.volumetricFogMode = VolumetricFogMode::On;
		const std::vector<Vector4> expected = renderer.draw(simple, 1);
		const std::vector<Vector4> actual = renderer.draw(volumetric, kSettled);
		float worst = 0.0f;
		for (size_t i = 0; i < expected.size(); i++) {
			worst = std::max(worst, glm::length(Vector3(expected[i] - actual[i])));
		}
		EXPECT_LT(worst, 0.03f) << "depth " << depth;
	}
}

TEST(FogOnScreen, ShadowsDarkenTheFog) {
	const GLTestContext context;
	REQUIRE_CONTEXT(context);
	Renderer renderer;
	View view = foggyView(VolumetricFogMode::On);
	view.environment.fogDensity = 0.03f;
	view.lights = {sun()};
	const float lit = brightness(Renderer::center(renderer.draw(view, kSettled)));
	view.occluded = true;
	const float shadowed = brightness(Renderer::center(renderer.draw(view, kSettled)));
	view.lights.clear();
	const float unlit = brightness(Renderer::center(renderer.draw(view, kSettled)));
	EXPECT_GT(lit, shadowed + 0.05f);
	EXPECT_NEAR(shadowed, unlit, 0.01f);
}

TEST(FogOnScreen, LampsGlow) {
	const GLTestContext context;
	REQUIRE_CONTEXT(context);
	Renderer renderer;
	View view = foggyView(VolumetricFogMode::On);
	const std::vector<Vector4> dark = renderer.draw(view, kSettled);
	LightSnapshot lamp;
	lamp.position = view.camera + Vector3(0.0f, 0.0f, -12.0f);
	lamp.range = 6.0f;
	lamp.intensity = 40.0f;
	view.lights = {lamp};
	const std::vector<Vector4> glowing = renderer.draw(view, kSettled);
	EXPECT_GT(Renderer::center(glowing).x, Renderer::center(dark).x + 0.1f);
	EXPECT_NEAR(glowing[0].x, dark[0].x, 0.01f) << "beyond the lamp's range";
}

TEST(FogOnScreen, LocalVolumesNeedNoOtherFog) {
	const GLTestContext context;
	REQUIRE_CONTEXT(context);
	Renderer renderer;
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
	const std::vector<Vector4> behind = renderer.draw(view, kSettled);
	EXPECT_LT(Renderer::center(behind).x, 0.02f);
	EXPECT_NEAR(behind[0].x, 1.0f, 0.001f);
	view.depth = 10.0f;	 // the wall now stands before the ball
	EXPECT_NEAR(Renderer::center(renderer.draw(view, kSettled)).x, 1.0f, 0.001f);
}

TEST(FogOnScreen, TheSkyKeepsItsShare) {
	const GLTestContext context;
	REQUIRE_CONTEXT(context);
	Renderer renderer;
	View view = foggyView(VolumetricFogMode::Off);
	view.depth = kSky;
	view.environment.fogSkyAmount = 0.0f;
	const float clear = Renderer::center(renderer.draw(view, 1)).x;
	view.environment.fogSkyAmount = 1.0f;
	const float covered = Renderer::center(renderer.draw(view, 1)).x;
	const FogUBOData fog = fog::resolve(view.environment, {}, {});
	const float rise = std::tan(kFov / 2) / kHeight;  // the pixel looks up by half its height
	const float near = std::exp(-fog::opticalDepth(fog, view.camera.y, rise, 0.0f, fog.grid.x));
	EXPECT_NEAR(clear, near, 0.01f) << "fog within volumetricFogDistance always counts";
	EXPECT_LT(covered, 0.01f);
	view.environment.fogMaxOpacity = 0.7f;
	EXPECT_NEAR(Renderer::center(renderer.draw(view, 1)).x, 0.3f, 0.01f);
}

TEST(FogOnScreen, HistorySurvivesAMoveOfTheRenderOrigin) {
	const GLTestContext context;
	REQUIRE_CONTEXT(context);
	Renderer renderer;
	View view = foggyView(VolumetricFogMode::On);
	view.environment.volumetricFogNoise = 1.0f;
	view.environment.windStrength = 0.0f;
	view.camera.x = 2047.0f;
	const std::vector<Vector4> before = renderer.draw(view, kSettled);
	view.origin.x = 2048.0;
	view.camera.x -= 2048.0f;
	const std::vector<Vector4> after = renderer.draw(view, 1);
	float worst = 0.0f;
	for (size_t i = 0; i < before.size(); i++) {
		worst = std::max(worst, std::abs(before[i].x - after[i].x));
	}
	EXPECT_LT(worst, 0.02f);
}

TEST(FogOnScreen, SettledFogDoesNotFlicker) {
	const GLTestContext context;
	REQUIRE_CONTEXT(context);
	Renderer renderer;
	View view = foggyView(VolumetricFogMode::On);
	view.environment.volumetricFogNoise = 1.0f;
	view.environment.windStrength = 0.0f;
	LightSnapshot lamp;
	lamp.position = view.camera + Vector3(1.0f, 0.0f, -12.0f);
	lamp.range = 8.0f;
	lamp.intensity = 20.0f;
	view.lights = {sun(), lamp};
	std::vector<Vector4> previous = renderer.draw(view, kSettled);
	float worst = 0.0f;
	for (int frame = 0; frame < 20; frame++) {
		const std::vector<Vector4> next = renderer.draw(view, 1);
		for (size_t i = 0; i < next.size(); i++) {
			worst = std::max(worst, std::abs(next[i].x - previous[i].x) / next[i].x);
		}
		previous = next;
	}
	EXPECT_LT(worst, 0.02f);
}
