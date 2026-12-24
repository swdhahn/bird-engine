#include "SnapshotInterpolator.h"

#include <algorithm>
#include <iterator>

namespace bird {
namespace {

/** Several seconds of poses; only a stalled display lets them pile up. */
constexpr size_t kMaxSamples = 256;

}  // namespace

void SnapshotInterpolator::push(double seconds, const NetPose& pose) {
	if (!m_samples.empty() && seconds <= m_samples.back().seconds) return;
	if (m_samples.size() == kMaxSamples) m_samples.pop_front();
	m_samples.push_back({seconds, pose});
}

void SnapshotInterpolator::holdUntil(double seconds) {
	if (!m_samples.empty()) push(seconds, NetPose(m_samples.back().pose));
}

void SnapshotInterpolator::discardBefore(double seconds) {
	while (m_samples.size() > 1 && m_samples[1].seconds <= seconds) m_samples.pop_front();
}

bool SnapshotInterpolator::sample(double seconds, NetPose& out) const {
	if (m_samples.empty()) return false;
	auto next = std::upper_bound(m_samples.begin(), m_samples.end(), seconds,
			[](double wanted, const Sample& sample) { return wanted < sample.seconds; });
	if (next == m_samples.begin()) {
		out = next->pose;
		return true;
	}
	const Sample& before = *std::prev(next);
	out = before.pose;
	if (next == m_samples.end()) return true;
	const Sample& after = *next;
	const double span = after.seconds - before.seconds;
	const double distance = glm::length(after.pose.position - before.pose.position);
	if (distance > kTeleportSpeed * span) return true;
	const double fraction = (seconds - before.seconds) / span;
	if (!(fraction >= 0.0 && fraction <= 1.0)) return true;
	// Written so that equal ends give exactly that value. glm::mix() would change
	// the last digit in every frame, and rebuild the collision shape each time.
	const auto part = static_cast<float>(fraction);
	const NetPose& from = before.pose;
	const NetPose& to = after.pose;
	out.position = from.position + (to.position - from.position) * fraction;
	out.rotation = from.rotation == to.rotation ? from.rotation
												: glm::slerp(from.rotation, to.rotation, part);
	out.scale = from.scale + (to.scale - from.scale) * part;
	return true;
}

}  // namespace bird
