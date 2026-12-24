#ifndef BIRD_NETWORK_NETSTATSREPORT_H
#define BIRD_NETWORK_NETSTATSREPORT_H

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "replication/ReplicationSystem.h"
#include "session/NetSession.h"

namespace bird {

/** Turns the counters of a session into readable lines, with rates per second. */
class NetStatsReport {
   public:
	/** Links described one by one; the rest are only counted. */
	static constexpr size_t kMaxLinks = 8;

	/**
	 * Describes the session now. Rates cover the time since the previous call.
	 * @param nowSeconds Monotonic time.
	 */
	std::vector<std::string> describe(
			const NetSession& session, const ReplicationSystem& replication, double nowSeconds);

   private:
	double m_previousSeconds = 0.0;
	uint32_t m_epoch = 0;
	std::map<uint32_t, NetStats> m_previousLinks;
	ReplicationTotals m_previousTotals;
};

}  // namespace bird

#endif	// BIRD_NETWORK_NETSTATSREPORT_H
