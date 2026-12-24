#ifndef BIRD_NETWORK_RPC_CALLLIMITER_H
#define BIRD_NETWORK_RPC_CALLLIMITER_H

#include <cstdint>
#include <unordered_map>

namespace bird {

/** Limits how often one player makes each remote call, and recognizes flooding. */
class CallLimiter {
   public:
	/**
	 * @param burstSeconds Calls saved up during this much silence may come at once.
	 */
	explicit CallLimiter(double burstSeconds) : m_burstSeconds(burstSeconds) {}

	/**
	 * Counts one call.
	 * @param callId Which call.
	 * @param callsPerSecond Sustained rate allowed.
	 * @param nowSeconds Monotonic time.
	 * @return False when the call exceeds its rate and must be dropped.
	 */
	bool admit(uint32_t callId, double callsPerSecond, double nowSeconds);

	/** True once so many calls were dropped that no honest program made them. */
	bool flooding() const;

   private:
	struct Allowance {
		double calls = 0.0;
		double updated = 0.0;
	};

	double m_burstSeconds;
	std::unordered_map<uint32_t, Allowance> m_allowances;
	double m_dropped = 0.0;
	double m_droppedUpdated = 0.0;
};

}  // namespace bird

#endif	// BIRD_NETWORK_RPC_CALLLIMITER_H
