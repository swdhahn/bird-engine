#ifndef BIRD_BODYSTATE_H
#define BIRD_BODYSTATE_H

#include <cstdint>
#include <optional>
#include <vector>

#include "../util/Math.h"

namespace bird {

/** What a vehicle remembers from one step to the next. */
struct DriveState {
	float engineRpm = 0.0f;
	/** -1 reverse, 0 neutral, 1 and higher forward. */
	int32_t gear = 0;
	/** 0 (open) to 1 (closed). */
	float clutch = 1.0f;
	/** Remaining seconds of the change of gear, the clutch release, and the pause after it. */
	float switchSeconds = 0.0f;
	float releaseSeconds = 0.0f;
	float pauseSeconds = 0.0f;
	/** Turning speed of each wheel (rad/s). */
	std::vector<float> wheelSpeeds;
};

/** A rigid body between two steps. */
struct BodyState {
	WorldVector3 position{0.0};
	Quaternion rotation{1.0f, 0.0f, 0.0f, 0.0f};
	Vector3 linearVelocity{0.0f};
	Vector3 angularVelocity{0.0f};
	/** Present when the object has a simulated VehicleComponent. */
	std::optional<DriveState> drive;
	/**
	 * What the solver remembers, for an exact repetition in the same process.
	 * Never send this: it refers to memory and bodies of this machine.
	 */
	std::vector<uint8_t> memory;
};

}  // namespace bird

#endif	// !BIRD_BODYSTATE_H
