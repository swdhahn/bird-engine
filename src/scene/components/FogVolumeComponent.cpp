#include "FogVolumeComponent.h"

#include <cmath>
#include <stdexcept>
#include <string>

#include "../../Application.h"

namespace bird {

namespace {

void require(bool condition, const char* message) {
	if (!condition) throw std::invalid_argument(std::string("FogVolumeComponent: ") + message);
}

bool isPositive(float value) {
	return std::isfinite(value) && value > 0.0f;
}

bool isNotNegative(float value) {
	return std::isfinite(value) && value >= 0.0f;
}

}  // namespace

FogVolumeComponent::~FogVolumeComponent() {
	FogVolumeComponent::deinit();
}

void FogVolumeComponent::init() {
	if (m_registered || !APPLICATION || !APPLICATION->getGraphicsPipeline()) return;
	APPLICATION->getGraphicsPipeline()->addFogVolume(this);
	m_registered = true;
}

void FogVolumeComponent::deinit() {
	if (!m_registered) return;
	m_registered = false;
	if (APPLICATION && APPLICATION->getGraphicsPipeline()) {
		APPLICATION->getGraphicsPipeline()->removeFogVolume(this);
	}
}

void FogVolumeComponent::setShape(FogVolumeShape shape) {
	require(shape == FogVolumeShape::Box || shape == FogVolumeShape::Sphere, "unknown shape");
	m_shape = shape;
}

void FogVolumeComponent::setSize(const Vector3& size) {
	require(isPositive(size.x) && isPositive(size.y) && isPositive(size.z),
			"size must be positive and finite");
	m_size = size;
}

void FogVolumeComponent::setColor(const Vector3& color) {
	require(isNotNegative(color.x) && isNotNegative(color.y) && isNotNegative(color.z),
			"color must be finite and not negative");
	m_color = color;
}

void FogVolumeComponent::setDensity(float density) {
	require(isNotNegative(density), "density must be finite and not negative");
	m_density = density;
}

void FogVolumeComponent::setEdgeSoftness(float meters) {
	require(isNotNegative(meters), "edge softness must be finite and not negative");
	m_edgeSoftness = meters;
}

void FogVolumeComponent::setHeightFalloff(float meters) {
	require(isNotNegative(meters), "height falloff must be finite and not negative");
	m_heightFalloff = meters;
}

}  // namespace bird
