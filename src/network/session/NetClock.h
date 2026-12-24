#ifndef BIRD_NETWORK_SESSION_NETCLOCK_H
#define BIRD_NETWORK_SESSION_NETCLOCK_H

#include <array>
#include <cstddef>

namespace bird {

/**
 * Advances a time by `elapsed` and corrects at most 5 percent of that toward
 * `target`, so the result never runs backward. A gross error jumps instead.
 */
double glideToward(double current, double elapsed, double target);

/**
 * Client estimate of the server's simulation time.
 *
 * Of the recent samples, the one with the shortest round trip is trusted,
 * because queueing delay only ever lengthens a trip. The estimate then glides
 * toward that value by running at most 5 percent fast or slow, so time never
 * moves backward; only a gross error causes a jump.
 */
class NetClock {
   public:
	/**
	 * Adds one ping exchange.
	 * @param sentAt Local time the ping left.
	 * @param receivedAt Local time the answer arrived.
	 * @param serverSeconds Server simulation time stated in the answer.
	 */
	void addSample(double sentAt, double receivedAt, double serverSeconds);

	/** Advances the estimate. Call once per frame. */
	void update(double nowSeconds);

	/** Estimated server simulation time at the latest update(). */
	double serverSeconds() const {
		return m_estimate;
	}
	bool synchronized() const {
		return m_count > 0;
	}
	/** Shortest recent round trip, in seconds. */
	double roundTripSeconds() const {
		return m_bestRoundTrip;
	}
	void reset() {
		*this = NetClock();
	}

   private:
	struct Sample {
		double roundTrip = 0.0;
		double offset = 0.0;
	};

	std::array<Sample, 16> m_samples{};
	size_t m_count = 0;
	double m_bestRoundTrip = 0.0;
	double m_targetOffset = 0.0;
	double m_estimate = 0.0;
	double m_updated = 0.0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_SESSION_NETCLOCK_H
