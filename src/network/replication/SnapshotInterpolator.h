#ifndef BIRD_NETWORK_REPLICATION_SNAPSHOTINTERPOLATOR_H
#define BIRD_NETWORK_REPLICATION_SNAPSHOTINTERPOLATOR_H

#include <deque>

#include "EntityState.h"

namespace bird {

/**
 * Turns timestamped poses into smooth motion by displaying the past.
 *
 * Beyond the newest pose the object holds still: guessing onward would carry
 * an object that just stopped through walls.
 */
class SnapshotInterpolator {
   public:
	/** Faster motion between two poses is a teleport, shown as a jump. Metres per second. */
	static constexpr double kTeleportSpeed = 400.0;

	/** Adds a pose. Poses not newer than the latest are ignored. */
	void push(double seconds, const NetPose& pose);

	/**
	 * States that the object kept its latest pose until `seconds`, so that
	 * motion after a rest starts then and not at the previous pose's time.
	 */
	void holdUntil(double seconds);

	/**
	 * Computes the pose at a time and discards poses no longer needed.
	 * Calls must not go back in time.
	 * @return False while no pose is known.
	 */
	bool sample(double seconds, NetPose& out);

   private:
	struct Sample {
		double seconds = 0.0;
		NetPose pose;
	};
	std::deque<Sample> m_samples;
};

}  // namespace bird

#endif	// BIRD_NETWORK_REPLICATION_SNAPSHOTINTERPOLATOR_H
