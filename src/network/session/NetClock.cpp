#include "NetClock.h"

#include <algorithm>
#include <cmath>

namespace bird {
namespace {

constexpr double kMaximumSlew = 0.05;
constexpr double kJumpThreshold = 0.25;

}  // namespace

void NetClock::addSample(double sentAt, double receivedAt, double serverSeconds) {
	const double roundTrip = std::max(0.0, receivedAt - sentAt);
	m_samples[m_count % m_samples.size()] = {
			roundTrip, serverSeconds + roundTrip * 0.5 - receivedAt};
	m_count++;
	const auto end = m_samples.begin() + std::min(m_count, m_samples.size());
	const auto best =
			std::min_element(m_samples.begin(), end, [](const Sample& left, const Sample& right) {
				return left.roundTrip < right.roundTrip;
			});
	m_bestRoundTrip = best->roundTrip;
	m_targetOffset = best->offset;
}

void NetClock::update(double nowSeconds) {
	if (!synchronized()) return;
	const double target = nowSeconds + m_targetOffset;
	const double elapsed = std::max(0.0, nowSeconds - m_updated);
	m_updated = nowSeconds;
	const double error = target - (m_estimate + elapsed);
	if (!m_running || std::fabs(error) > kJumpThreshold) {
		m_running = true;
		m_estimate = target;
		return;
	}
	const double slew = elapsed * kMaximumSlew;
	m_estimate += elapsed + std::clamp(error, -slew, slew);
}

}  // namespace bird
