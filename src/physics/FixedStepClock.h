#ifndef BIRD_FIXEDSTEPCLOCK_H
#define BIRD_FIXEDSTEPCLOCK_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>

#include "../util/Constants.h"

namespace bird {

/**
 * Converts variable frame times into a whole number of fixed simulation
 * steps (the classic accumulator loop).
 *
 * Long frames are clamped (maxFrameTime) and at most maxSteps steps run per
 * frame; time beyond that is dropped, so a slow machine slows the
 * simulation down instead of spiralling into ever longer frames.
 */
class FixedStepClock {
   public:
	/**
	 * @param step Fixed step length in seconds.
	 * @param maxSteps Maximum steps returned by one advance().
	 * @param maxFrameTime Frame deltas are clamped to this many seconds.
	 * @throws std::invalid_argument for a non-positive step, maxSteps or
	 *         maxFrameTime.
	 */
	explicit FixedStepClock(float step = 1.0f / 60.0f, int maxSteps = 8,
							float maxFrameTime = 0.25f) {
		setStep(step);
		if (maxSteps <= 0 || maxFrameTime <= 0.0f) {
			throw std::invalid_argument("FixedStepClock: limits must be positive");
		}
		m_maxSteps = maxSteps;
		m_maxFrameTime = maxFrameTime;
	}

	/**
	 * Adds one frame's elapsed time, multiplied by the time scale.
	 * @param frameDelta Seconds since the previous frame (negative counts as 0).
	 * @return Number of fixed steps to simulate now.
	 */
	int advance(double frameDelta) {
		m_accumulator += std::clamp(frameDelta, 0.0, double(m_maxFrameTime)) * m_timeScale;
		// The epsilon keeps a frame of exactly one step from rounding to 0.
		int steps = static_cast<int>((m_accumulator + 1e-7) / m_step);
		if (steps > m_maxSteps) {
			steps = m_maxSteps;
			m_accumulator = 0.0;  // drop the backlog
		} else {
			m_accumulator = std::max(0.0, m_accumulator - steps * double(m_step));
		}
		return steps;
	}

	/**
	 * Numbers the step about to be simulated. The frame loop calls this once
	 * for each step advance() granted, before simulating that step.
	 */
	BIRD_NO_EXPORT void beginStep() {
		m_tick++;
		m_simulatedSeconds += m_step;
	}

	/** Steps begun so far: inside a step, the number of that step, from 1. */
	uint64_t getTick() const { return m_tick; }

	/**
	 * Simulated time in seconds, including the part of a step still waiting.
	 * Dropped backlog and pauses do not count.
	 */
	double getSimulationSeconds() const { return m_simulatedSeconds + m_accumulator; }

	/**
	 * Runs the simulation faster or slower than real time without changing
	 * the step length. A network client uses small corrections to stay
	 * aligned with its server.
	 * @throws std::invalid_argument unless the scale is positive and finite.
	 */
	void setTimeScale(double scale) {
		if (!(scale > 0.0) || !std::isfinite(scale)) {
			throw std::invalid_argument("FixedStepClock: time scale must be positive and finite");
		}
		m_timeScale = scale;
	}
	double getTimeScale() const { return m_timeScale; }

	/** @throws std::invalid_argument for a non-positive step. */
	void setStep(float step) {
		if (!(step > 0.0f)) {
			throw std::invalid_argument("FixedStepClock: step must be positive");
		}
		m_step = step;
	}

	float getStep() const { return m_step; }
	int getMaxSteps() const { return m_maxSteps; }
	/** Leftover time not yet simulated, in seconds. */
	double getAccumulator() const { return m_accumulator; }
	/** Fraction of a step left over, in [0, 1): for render interpolation. */
	float getAlpha() const { return float(m_accumulator / m_step); }

   private:
	float m_step = 1.0f / 60.0f;
	int m_maxSteps = 8;
	float m_maxFrameTime = 0.25f;
	double m_accumulator = 0.0;
	double m_timeScale = 1.0;
	double m_simulatedSeconds = 0.0;
	uint64_t m_tick = 0;
};

}  // namespace bird

#endif	// !BIRD_FIXEDSTEPCLOCK_H
