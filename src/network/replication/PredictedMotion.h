#ifndef BIRD_NETWORK_REPLICATION_PREDICTEDMOTION_H
#define BIRD_NETWORK_REPLICATION_PREDICTEDMOTION_H

#include <cstddef>
#include <cstdint>
#include <deque>

#include "../../physics/CharacterControllerComponent.h"
#include "NetworkInputComponent.h"

namespace bird {

/**
 * Remembers the inputs of the locally controlled object, and corrects its
 * predicted character when the host's result differs.
 */
class PredictedMotion {
   public:
	struct Step {
		uint32_t sequence = 0;
		NetInput input;
		/** After the step. */
		CharacterState state;
	};

	/** Starts a step. @return Its sequence number, from 1. */
	uint32_t begin(const NetInput& input);

	/** Records the outcome of the step and fades an earlier correction. */
	void finish(CharacterControllerComponent& character, float fixedDelta);

	/** Forgets inputs the host has consumed. */
	void acknowledge(uint32_t sequence);

	/**
	 * Compares the host's state after a step with the prediction. When they
	 * differ, returns the character to the host's state and repeats every
	 * later step. The visible position glides to the corrected one.
	 * @return True when a correction was necessary.
	 */
	bool reconcile(uint32_t sequence, const CharacterState& truth, NetworkInputComponent& input,
			CharacterControllerComponent& character, float fixedDelta);

	/** Steps the host has not confirmed, oldest first. */
	const std::deque<Step>& pending() const {
		return m_steps;
	}

   private:
	std::deque<Step> m_steps;
	uint32_t m_sequence = 0;
	WorldVector3 m_visualOffset{0.0};
};

}  // namespace bird

#endif	// BIRD_NETWORK_REPLICATION_PREDICTEDMOTION_H
