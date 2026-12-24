#include "InputQueue.h"

#include <algorithm>

namespace bird {
namespace {

constexpr size_t kStartDepth = 3;
/** Inputs that never got used within a window are needless delay. */
constexpr size_t kSpareDepth = 3;
constexpr size_t kCrowdedDepth = 12;
constexpr size_t kMaxDepth = 32;
constexpr uint32_t kWindowSteps = 60;
/** Bounds how much faster than real time a cheating client's inputs can act. */
constexpr uint32_t kExtraInterval = 8;

}  // namespace

void InputQueue::push(uint32_t sequence, const NetInput& input) {
	if (sequence <= m_lastTaken || m_waiting.size() >= kMaxDepth) return;
	m_waiting.emplace(sequence, input);
}

void InputQueue::pop(NetInput& out) {
	const auto oldest = m_waiting.begin();
	m_lastTaken = oldest->first;
	out = oldest->second;
	m_waiting.erase(oldest);
}

size_t InputQueue::take(NetInput (&out)[kMaxTaken]) {
	m_stepsSinceExtra++;
	if (!m_flowing && m_waiting.size() >= kStartDepth) {
		m_flowing = true;
		m_windowSteps = 0;
		m_lowest = kMaxDepth;
	}
	if (m_waiting.empty()) m_flowing = false;
	if (!m_flowing) {
		m_starvedSteps++;
		return 0;
	}
	m_starvedSteps = 0;
	pop(out[0]);
	m_lowest = std::min(m_lowest, m_waiting.size());
	bool excessive = m_waiting.size() > kCrowdedDepth;
	if (++m_windowSteps == kWindowSteps) {
		excessive = excessive || m_lowest > kSpareDepth;
		m_windowSteps = 0;
		m_lowest = kMaxDepth;
	}
	if (!excessive || m_stepsSinceExtra < kExtraInterval) return 1;
	m_stepsSinceExtra = 0;
	pop(out[1]);
	return 2;
}

}  // namespace bird
