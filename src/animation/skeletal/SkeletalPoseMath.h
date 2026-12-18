#ifndef BIRD_ANIMATION_SKELETALPOSEMATH_H
#define BIRD_ANIMATION_SKELETALPOSEMATH_H

#include <cmath>
#include <stdexcept>
#include <string>

#include "../../util/Math.h"

namespace bird {

/**
 * Normalizes a caller-supplied rotation.
 * @param caller Prefix for the error message.
 * @throws std::invalid_argument for a non-finite or zero-length rotation.
 */
inline Quaternion requireUnitRotation(const Quaternion& rotation, const char* caller) {
	const float lengthSq = glm::dot(rotation, rotation);
	if (!std::isfinite(lengthSq) || lengthSq <= 1e-12f) {
		throw std::invalid_argument(std::string(caller) + ": rotation must be finite and non-zero");
	}
	return rotation * (1.0f / std::sqrt(lengthSq));
}

/**
 * Rotation of an affine matrix with scale (including non-uniform scale)
 * removed from its basis columns.
 */
inline Quaternion rotationOf(const Matrix4& affine) {
	Matrix3 basis(affine);
	for (int axis = 0; axis < 3; axis++) {
		const float length = glm::length(basis[axis]);
		if (length > 1e-12f) basis[axis] /= length;
	}
	return glm::normalize(glm::quat_cast(basis));
}

}  // namespace bird

#endif	// BIRD_ANIMATION_SKELETALPOSEMATH_H
