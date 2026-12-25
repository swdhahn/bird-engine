#include "FogTestRenderer.h"

#include <gtest/gtest.h>

#include <cmath>

using namespace bird;

namespace {

constexpr float kNear = 0.1f;
constexpr float kFar = 4000.0f;
constexpr float kAspect =
		static_cast<float>(FogTestRenderer::kWidth) / FogTestRenderer::kHeight;

}  // namespace

std::vector<Vector4> FogTestRenderer::draw(const FogTestView& view, int frames) {
	Frame frame{view, view.lights};
	const Matrix4 projection = glm::perspective(kFov, kAspect, kNear, kFar);
	const Matrix4 camera = glm::translate(Matrix4(1.0f), view.camera);
	frame.globals.perspective = projection;
	frame.globals.view = glm::inverse(camera);
	frame.globals.viewPos = Vector4(view.camera, 1.0f);
	frame.globals.inverseProjection = glm::inverse(projection);
	frame.globals.inverseView = camera;
	frame.globals.screenSize = Vector4(kWidth, kHeight, 1.0f / kWidth, 1.0f / kHeight);

	frame.fog.viewProjection = projection * frame.globals.view;
	frame.fog.cameraPosition = view.camera;
	frame.fog.renderOrigin = view.origin;
	frame.fog.frustum = Frustum::fromViewProjection(frame.fog.viewProjection);
	frame.fog.deltaSeconds = 1.0f / 60.0f;

	ShadowCameraInfo shadowCamera;
	shadowCamera.inverseView = camera;
	shadowCamera.position = view.camera;
	shadowCamera.fovY = kFov;
	shadowCamera.aspect = kAspect;
	shadowCamera.nearPlane = kNear;
	shadowCamera.shadowDistance = view.environment.shadowDistance;
	frame.shadows =
			planShadows(frame.lights, shadowCamera, frame.fog.frustum, shadowSettings());

	std::vector<size_t> all(frame.lights.size());
	for (size_t i = 0; i < all.size(); i++) all[i] = i;
	frame.lightsBlock = buildLightsBlock(frame.lights, all);
	if (view.depth != FogTestView::kSky) {
		frame.depth = (kFar / (kFar - kNear)) * (1.0f - kNear / view.depth);
	}

	for (int i = 0; i < frames; i++) drawFrame(frame);
	const std::vector<Vector4> pixels = readImage();
	for (const Vector4& pixel : pixels) {
		EXPECT_TRUE(std::isfinite(pixel.x + pixel.y + pixel.z));
	}
	return pixels;
}

std::unique_ptr<FogTestRenderer> createFogTestRenderer(const std::string& renderer) {
#ifdef BIRD_TEST_VULKAN
	if (renderer == "Vulkan") return createVKFogTestRenderer();
#endif
	if (renderer == "OpenGL") return createGLFogTestRenderer();
	throw std::invalid_argument("createFogTestRenderer: unknown renderer " + renderer);
}
