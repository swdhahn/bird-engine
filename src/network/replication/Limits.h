#ifndef BIRD_NETWORK_REPLICATION_LIMITS_H
#define BIRD_NETWORK_REPLICATION_LIMITS_H

#include <cmath>

#include "../../util/Math.h"

/**
 * Bounds on physical values that arrive from another machine.
 *
 * A finite number may still overflow within the physics simulation, which ends
 * the program. Hosts keep to the same bounds when they send.
 */
namespace bird::limits {

/** Metres from the origin, along each axis. */
constexpr double kPosition = 4.0e12;
/** Magnitude of a scale factor. */
constexpr float kScale = 1.0e4f;
/** Smallest magnitude of a scale factor on an object with a collision shape. */
constexpr float kSolidScale = 1.0e-3f;
/** Metres or radians per second. */
constexpr float kSpeed = 1.0e5f;
/** State of a vehicle: revolutions per minute, wheel speeds, and seconds. */
constexpr float kDrive = 1.0e6f;

/** Server time. */
constexpr double kSeconds = 1.0e9;
/** Speed, phase, and fade of an animation. */
constexpr float kAnimation = 1.0e6f;
/** A number that a player enters without a declared range. */
constexpr double kInput = 1.0e9;

/** False also for a value that is not a number. */
inline bool within(float value, float limit) {
	return std::fabs(value) <= limit;
}
inline bool within(double value, double limit) {
	return std::fabs(value) <= limit;
}

}  // namespace bird::limits

#endif	// BIRD_NETWORK_REPLICATION_LIMITS_H
