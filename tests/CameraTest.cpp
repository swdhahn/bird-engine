#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <stdexcept>

#include "scene/Camera.h"

using namespace bird;

namespace {

/** A 1600x900 camera at the origin looking down -Z. */
std::unique_ptr<Camera> makeCamera() {
	auto camera = std::make_unique<Camera>(1600, 900);
	camera->setWorldPosition(Vector3(0.0f));  // the constructor offsets +5 Z
	camera->setLocalPosition(Vector3(0.0f));
	camera->updateTransformationMatrix();
	return camera;
}

}  // namespace

TEST(Camera, FieldOfViewAndClipPlanesAreAdjustable) {
	auto cameraOwner = makeCamera();
	Camera& camera = *cameraOwner;
	EXPECT_NEAR(camera.getFieldOfViewDegrees(), 70.0f, 1e-4f);
	const Matrix4 before = camera.getPerspectiveMatrix();
	camera.setFieldOfViewDegrees(90.0f);
	EXPECT_NEAR(camera.getFieldOfView(), glm::half_pi<float>(), 1e-5f);
	EXPECT_NE(camera.getPerspectiveMatrix(), before);
	// A 90 degree vertical FOV puts a point at 45 degrees up on the top edge.
	EXPECT_NEAR(camera.worldToViewport(Vector3(0.0f, 10.0f, -10.0f)).y, 0.0f,
				1e-4f);

	camera.setClipPlanes(0.5f, 250.0f);
	EXPECT_FLOAT_EQ(camera.getNearPlane(), 0.5f);
	EXPECT_FLOAT_EQ(camera.getFarPlane(), 250.0f);
	// The projection survives a resize with the new values.
	camera.setViewportSize(800, 800);
	EXPECT_NEAR(camera.getFieldOfViewDegrees(), 90.0f, 1e-4f);
}

TEST(Camera, RejectsInvalidProjectionParameters) {
	auto cameraOwner = makeCamera();
	Camera& camera = *cameraOwner;
	EXPECT_THROW(camera.setFieldOfViewDegrees(0.0f), std::invalid_argument);
	EXPECT_THROW(camera.setFieldOfViewDegrees(180.0f), std::invalid_argument);
	EXPECT_THROW(camera.setFieldOfView(NAN), std::invalid_argument);
	EXPECT_THROW(camera.setClipPlanes(0.0f, 10.0f), std::invalid_argument);
	EXPECT_THROW(camera.setClipPlanes(5.0f, 5.0f), std::invalid_argument);
	EXPECT_NEAR(camera.getFieldOfViewDegrees(), 70.0f, 1e-4f);	// unchanged
}

TEST(Camera, WorldToScreenMapsTheViewCentreAndEdges) {
	auto cameraOwner = makeCamera();
	Camera& camera = *cameraOwner;
	const Vector3 centre = camera.worldToScreen(Vector3(0.0f, 0.0f, -10.0f));
	EXPECT_NEAR(centre.x, 800.0f, 1e-2f);
	EXPECT_NEAR(centre.y, 450.0f, 1e-2f);
	EXPECT_NEAR(centre.z, 10.0f, 1e-4f);  // metres in front of the camera

	// Up and right in the world is up (smaller y) and right on screen.
	const Vector3 upRight = camera.worldToViewport(Vector3(1.0f, 1.0f, -10.0f));
	EXPECT_GT(upRight.x, 0.5f);
	EXPECT_LT(upRight.y, 0.5f);

	EXPECT_TRUE(camera.isOnScreen(Vector3(0.0f, 0.0f, -10.0f)));
	EXPECT_FALSE(camera.isOnScreen(Vector3(0.0f, 0.0f, 10.0f)));  // behind
	EXPECT_LT(camera.worldToViewport(Vector3(0.0f, 0.0f, 10.0f)).z, 0.0f);
	EXPECT_FALSE(camera.isOnScreen(Vector3(500.0f, 0.0f, -10.0f)));	// off side
	EXPECT_FALSE(camera.isOnScreen(Vector3(0.0f, 0.0f, -5000.0f)));	// past far
}

TEST(Camera, ViewportRaysInvertTheProjection) {
	auto cameraOwner = makeCamera();
	Camera& camera = *cameraOwner;
	camera.setLocalPosition(Vector3(3.0f, 2.0f, 1.0f));
	camera.setLocalRotation(glm::angleAxis(0.4f, Vector3(0, 1, 0)));
	camera.updateTransformationMatrix();
	for (const Vector3 target : {Vector3(-2.0f, 1.0f, -12.0f),
								 Vector3(4.0f, -3.0f, -20.0f)}) {
		const Vector3 viewport = camera.worldToViewport(target);
		const Vector3 direction =
			camera.viewportToWorldDirection(Vector2(viewport.x, viewport.y));
		const Vector3 expected =
			glm::normalize(target - camera.getEyePosition());
		EXPECT_NEAR(glm::dot(direction, expected), 1.0f, 1e-4f);
	}
	const Vector3 forward = camera.viewportToWorldDirection(Vector2(0.5f));
	EXPECT_NEAR(glm::length(forward), 1.0f, 1e-5f);
}
