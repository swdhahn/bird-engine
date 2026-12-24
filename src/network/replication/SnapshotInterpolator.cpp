#include "SnapshotInterpolator.h"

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

bool SnapshotInterpolator::sample(double seconds, NetPose& out) {
	if (m_samples.empty()) return false;
	while (m_samples.size() > 1 && m_samples[1].seconds <= seconds) m_samples.pop_front();
	const Sample& before = m_samples.front();
	out = before.pose;
	if (m_samples.size() == 1 || seconds <= before.seconds) return true;
	const Sample& after = m_samples[1];
	const double span = after.seconds - before.seconds;
	const double distance = glm::length(after.pose.position - before.pose.position);
	if (distance > kTeleportSpeed * span) return true;
	const double fraction = (seconds - before.seconds) / span;
	out.position = glm::mix(before.pose.position, after.pose.position, fraction);
	out.rotation =
			glm::slerp(before.pose.rotation, after.pose.rotation, static_cast<float>(fraction));
	out.scale = glm::mix(before.pose.scale, after.pose.scale, static_cast<float>(fraction));
	return true;
}

}  // namespace bird
