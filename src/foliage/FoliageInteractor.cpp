#include "FoliageInteractor.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace bird {

namespace {

std::vector<FoliageInteractor*>& registry() {
	static std::vector<FoliageInteractor*> interactors;
	return interactors;
}

}  // namespace

FoliageInteractor::FoliageInteractor(float radius, float strength)
	: m_radius(1.0f), m_strength(1.0f) {
	setRadius(radius);
	setStrength(strength);
}

FoliageInteractor::~FoliageInteractor() {
	auto& interactors = registry();
	interactors.erase(std::remove(interactors.begin(), interactors.end(), this), interactors.end());
}

void FoliageInteractor::init() {
	auto& interactors = registry();
	if (std::find(interactors.begin(), interactors.end(), this) == interactors.end()) {
		interactors.push_back(this);
	}
}

void FoliageInteractor::deinit() {
	auto& interactors = registry();
	interactors.erase(std::remove(interactors.begin(), interactors.end(), this), interactors.end());
}

void FoliageInteractor::setRadius(float radius) {
	if (!(radius > 0.0f) || !std::isfinite(radius)) {
		throw std::invalid_argument("FoliageInteractor: radius must be positive and finite");
	}
	m_radius = radius;
}

void FoliageInteractor::setStrength(float strength) {
	if (!(strength >= 0.0f) || !std::isfinite(strength)) {
		throw std::invalid_argument("FoliageInteractor: strength must be >= 0");
	}
	m_strength = strength;
}

WorldVector3 FoliageInteractor::getWorldCenter() {
	WorldObject* object = world_object();
	if (object == nullptr) return WorldVector3(m_offset);
	return object->getTransformPosition() + Matrix3(object->getTransformMatrix()) * m_offset;
}

const std::vector<FoliageInteractor*>& FoliageInteractor::all() {
	return registry();
}

}  // namespace bird
