#include "NetClock.h"

#include <algorithm>
#include <cmath>

namespace bird {
namespace {

constexpr double kMaximumSlew = 0.05;
constexpr double kJumpThreshold = 0.25;

}  // namespace

double glideToward(double current, double elapsed, double target) {
	const double error = target - (current + elapsed);
	if (std::fabs(error) > kJumpThreshold) return target;
	const double slew = elapsed * kMaximumSlew;
	return current + elapsed + std::clamp(error, -slew, slew);
}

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
	const double elapsed = std::max(0.0, nowSeconds - m_updated);
	m_updated = nowSeconds;
	m_estimate = glideToward(m_estimate, elapsed, nowSeconds + m_targetOffset);
}

}  // namespace bird
