#include "NetStatsReport.h"

#include <cstdio>

namespace bird {
namespace {

template <typename... Arguments>
std::string printed(const char* pattern, Arguments... arguments) {
	char text[160];
	std::snprintf(text, sizeof(text), pattern, arguments...);
	return text;
}

double perSecond(uint64_t now, uint64_t before, double elapsed) {
	return elapsed > 0.0 && now >= before ? static_cast<double>(now - before) / elapsed : 0.0;
}

}  // namespace

std::vector<std::string> NetStatsReport::describe(
		const NetSession& session, const ReplicationSystem& replication, double nowSeconds) {
	if (session.epoch() != m_epoch) {
		*this = NetStatsReport();
		m_epoch = session.epoch();
		m_previousSeconds = nowSeconds;
	}
	if (session.role() == NetRole::Offline) return {"Network: offline"};
	if (!session.active()) return {"Network: joining"};
	const double elapsed = nowSeconds - m_previousSeconds;
	m_previousSeconds = nowSeconds;

	const bool hosting = session.role() == NetRole::Host;
	std::vector<std::string> lines;
	lines.push_back(printed("%s, players: %zu, objects: %zu", hosting ? "Host" : "Client",
			session.roster().size(), replication.count()));
	std::map<uint32_t, NetStats> links;
	size_t omitted = 0;
	const auto describeLink = [&](uint32_t peerId, const std::string& name) {
		const std::optional<NetStats> link = session.stats(peerId);
		if (!link) return;
		if (links.size() == kMaxLinks) {
			omitted++;
			return;
		}
		links[peerId] = *link;
		const auto known = m_previousLinks.find(peerId);
		const NetStats before = known == m_previousLinks.end() ? *link : known->second;
		std::string line = printed("%s: %.0f ms, %.1f%% lost, %.1f KB/s out, %.1f KB/s in",
				name.c_str(), link->rttSeconds * 1000.0, link->packetLoss * 100.0,
				perSecond(link->bytesSent, before.bytesSent, elapsed) / 1024.0,
				perSecond(link->bytesReceived, before.bytesReceived, elapsed) / 1024.0);
		if (hosting) line += printed(", sees %zu", replication.visibleCount(peerId));
		lines.push_back(std::move(line));
	};
	if (hosting) {
		for (const auto& [peerId, name] : session.roster()) describeLink(peerId, name);
	} else {
		describeLink(kHostPeerId, "Server");
	}
	if (omitted > 0) lines.push_back(printed("and %zu more", omitted));
	m_previousLinks = std::move(links);

	if (hosting) {
		const ReplicationTotals totals = replication.totals();
		const uint64_t datagrams = totals.datagrams - m_previousTotals.datagrams;
		const uint64_t updates = totals.updates - m_previousTotals.updates;
		lines.push_back(printed("Objects per datagram: %.1f",
				datagrams == 0 ? 0.0 : static_cast<double>(updates) / double(datagrams)));
		m_previousTotals = totals;
	} else {
		lines.push_back(printed("Predictions corrected: %llu",
				static_cast<unsigned long long>(replication.correctionCount())));
	}
	const NetConditions& simulated = session.simulatedConditions();
	if (!simulated.perfect()) {
		lines.push_back(printed("Simulating %.0f to %.0f ms, %.1f%% loss",
				simulated.latencySeconds * 1000.0,
				(simulated.latencySeconds + simulated.jitterSeconds) * 1000.0,
				simulated.lossProbability * 100.0));
	}
	return lines;
}

}  // namespace bird
