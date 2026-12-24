#ifndef BIRD_NETWORK_REPLICATION_INPUTQUEUE_H
#define BIRD_NETWORK_REPLICATION_INPUTQUEUE_H

#include <cstddef>
#include <cstdint>
#include <map>

#include "NetworkInputComponent.h"

namespace bird {

/**
 * The host's waiting line for one player's inputs, consumed one per step.
 *
 * A few steps of delay hide network jitter. When the line runs dry it refills
 * before continuing, which adapts the delay to the link; a delay that proves
 * needlessly long shrinks again by taking two inputs in one step.
 */
class InputQueue {
   public:
	/** Most inputs one step can take. */
	static constexpr size_t kMaxTaken = 2;

	/** Adds an input. Known, consumed, and excessive inputs are ignored. */
	void push(uint32_t sequence, const NetInput& input);

	/**
	 * Takes the inputs of the next step.
	 * @return How many were written to `out`.
	 */
	size_t take(NetInput (&out)[kMaxTaken]);

	/** Sequence of the newest input taken; 0 before the first. */
	uint32_t lastTaken() const {
		return m_lastTaken;
	}
	/** Steps since an input was last available. */
	uint32_t starvedSteps() const {
		return m_starvedSteps;
	}

   private:
	void pop(NetInput& out);

	std::map<uint32_t, NetInput> m_waiting;
	uint32_t m_lastTaken = 0;
	uint32_t m_starvedSteps = 0;
	bool m_flowing = false;
	size_t m_lowest = 0;
	uint32_t m_windowSteps = 0;
	uint32_t m_stepsSinceExtra = 0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_REPLICATION_INPUTQUEUE_H
