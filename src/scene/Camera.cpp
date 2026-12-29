//
// Created by Seth Hahn on 10/5/23.
//

#include "Camera.h"

#include <cmath>
#include <stdexcept>

#include "../Application.h"

namespace bird {

Camera::Camera(uint32_t width, uint32_t height) : WorldObject() {
	setViewportSize(width, height);
	translate(WorldVector3(0.0, 0.0, 5.0));
	updateTransformationMatrix();
}

Camera::~Camera() {
	// The renderer keeps a raw pointer to the active camera.
	if (APPLICATION != nullptr && APPLICATION->getCamera() == this) {
		APPLICATION->setCamera(nullptr);
	}
}

void Camera::enable() {
	APPLICATION->setCamera(this);
}

WorldVector3 Camera::getEyePosition() const {
	return getWorldPosition() + getLocalPosition();
}

Matrix4 Camera::getViewMatrix() const {
	return getViewMatrix(WorldVector3(0.0));
}

Matrix4 Camera::getViewMatrix(const WorldVector3& origin) const {
	const Quaternion rotation = getWorldRotation() * getLocalRotation();
	return glm::toMat4(glm::conjugate(rotation)) *
		   glm::translate(Matrix4(1.0f), Vector3(origin - getEyePosition()));
}

const Matrix4& Camera::getPerspectiveMatrix() const {
	return m_perspectiveMatrix;
}

void Camera::setViewportSize(uint32_t width, uint32_t height) {
	if (width == 0 || height == 0) {
		throw std::invalid_argument("Camera: viewport size must be non-zero");
	}
	m_viewportWidth = width;
	m_viewportHeight = height;
	rebuildProjection();
}

void Camera::rebuildProjection() {
	m_perspectiveMatrix =
		createPerspectiveMatrix(m_viewportWidth, m_viewportHeight,
								m_fieldOfView, m_nearPlane, m_farPlane);
}

float Camera::getFieldOfViewDegrees() const {
	return glm::degrees(m_fieldOfView);
}

void Camera::setFieldOfView(float radians) {
	if (!std::isfinite(radians) || radians <= 0.0f ||
		radians >= glm::pi<float>()) {
		throw std::invalid_argument(
			"Camera::setFieldOfView: angle must be in (0, pi) radians");
	}
	m_fieldOfView = radians;
	rebuildProjection();
}

void Camera::setFieldOfViewDegrees(float degrees) {
	if (!std::isfinite(degrees) || degrees <= 0.0f || degrees >= 180.0f) {
		throw std::invalid_argument(
			"Camera::setFieldOfViewDegrees: angle must be in (0, 180)");
	}
	setFieldOfView(glm::radians(degrees));
}

void Camera::setClipPlanes(float nearPlane, float farPlane) {
	if (!std::isfinite(nearPlane) || !std::isfinite(farPlane) ||
		nearPlane <= 0.0f || farPlane <= nearPlane) {
		throw std::invalid_argument(
			"Camera::setClipPlanes: need 0 < near < far, both finite");
	}
	m_nearPlane = nearPlane;
	m_farPlane = farPlane;
	rebuildProjection();
}

Vector3 Camera::worldToViewport(const WorldVector3& world) const {
	const WorldVector3 eye = getEyePosition();
	const Vector4 view = getViewMatrix(eye) * Vector4(Vector3(world - eye), 1.0f);
	const float depth = -view.z;  // the camera looks down -Z
	const Vector4 clip = m_perspectiveMatrix * view;
	if (std::fabs(clip.w) < 1e-6f) return Vector3(0.5f, 0.5f, depth);
	// Behind the camera, w is negative and the divide mirrors the point;
	// dividing by |w| keeps the direction sensible for off-screen arrows.
	const Vector2 ndc = Vector2(clip.x, clip.y) / std::fabs(clip.w);
	return Vector3(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f, depth);
}

Vector3 Camera::worldToScreen(const WorldVector3& world) const {
	const Vector3 v = worldToViewport(world);
	return Vector3(v.x * static_cast<float>(m_viewportWidth),
				   v.y * static_cast<float>(m_viewportHeight), v.z);
}

bool Camera::isOnScreen(const WorldVector3& world) const {
	const Vector3 v = worldToViewport(world);
	return v.z >= m_nearPlane && v.z <= m_farPlane && v.x >= 0.0f &&
		   v.x <= 1.0f && v.y >= 0.0f && v.y <= 1.0f;
}

Vector3 Camera::viewportToWorldDirection(const Vector2& viewport) const {
	const Vector2 ndc(viewport.x * 2.0f - 1.0f, 1.0f - viewport.y * 2.0f);
	const Matrix4 inverse = glm::inverse(m_perspectiveMatrix * getViewMatrix(getEyePosition()));
	Vector4 nearPoint = inverse * Vector4(ndc, -1.0f, 1.0f);
	Vector4 farPoint = inverse * Vector4(ndc, 1.0f, 1.0f);
	nearPoint /= nearPoint.w;
	farPoint /= farPoint.w;
	return glm::normalize(Vector3(farPoint) - Vector3(nearPoint));
}

void Camera::setWorldEnvironment(WorldEnvironment env) {
	m_env = env;
}

WorldEnvironment& Camera::getWorldEnvironment() {
	return m_env;
}

}  // namespace bird
