#include "CallLimiter.h"

#include <algorithm>

namespace bird {
namespace {

constexpr double kFloodCalls = 100.0;
constexpr double kForgivenPerSecond = 10.0;

}  // namespace

bool CallLimiter::admit(uint32_t callId, double callsPerSecond, double nowSeconds) {
	const double capacity = std::max(1.0, callsPerSecond * m_burstSeconds);
	const auto [entry, first] = m_allowances.try_emplace(callId, Allowance{capacity, nowSeconds});
	Allowance& allowance = entry->second;
	const double elapsed = std::max(0.0, nowSeconds - allowance.updated);
	allowance.calls = std::min(capacity, allowance.calls + elapsed * callsPerSecond);
	allowance.updated = nowSeconds;
	if (allowance.calls >= 1.0) {
		allowance.calls -= 1.0;
		return true;
	}
	const double forgiven = std::max(0.0, nowSeconds - m_droppedUpdated) * kForgivenPerSecond;
	m_dropped = std::max(0.0, m_dropped - forgiven) + 1.0;
	m_droppedUpdated = nowSeconds;
	return false;
}

bool CallLimiter::flooding() const {
	return m_dropped > kFloodCalls;
}

}  // namespace bird
