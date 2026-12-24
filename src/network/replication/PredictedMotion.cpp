#include "PredictedMotion.h"

#include <algorithm>
#include <cmath>
#include <variant>

#include "../../scene/RemovalBan.h"

namespace bird {
namespace {

/** Two seconds of steps; a link this far behind times out soon. */
constexpr size_t kMaxSteps = 120;
/**
 * Steps that may be repeated for each genuine one, on average. An ordinary link
 * stays far below; on a slow one, corrections become rarer instead of costlier.
 */
constexpr size_t kRepeatsPerStep = 8;
/** A larger correction is a teleport and shows at once. */
constexpr double kLargestGlide = 2.0;
constexpr float kGlideRate = 12.0f;
const Quaternion kNoTurn(1.0f, 0.0f, 0.0f, 0.0f);

/** Marks a replay for as long as it lasts, exceptions included. */
class ReplayScope {
   public:
	explicit ReplayScope(NetworkInputSource& input) : m_input(input) {
		m_input._setReplaying(true);
	}
	~ReplayScope() {
		m_input._setReplaying(false);
	}
	ReplayScope(const ReplayScope&) = delete;
	ReplayScope& operator=(const ReplayScope&) = delete;

   private:
	NetworkInputSource& m_input;
};

}  // namespace

uint32_t PredictedMotion::begin(const NetInput& input) {
	if (m_steps.size() == kMaxSteps) m_steps.pop_front();
	m_steps.push_back({++m_sequence, input, {}});
	m_debt -= std::min(m_debt, kRepeatsPerStep);
	return m_sequence;
}

void PredictedMotion::finish(PredictedBody& body, float fixedDelta) {
	if (!m_steps.empty()) m_steps.back().state = body.save();
	if (!m_gliding) return;
	const float remaining = std::exp(-kGlideRate * fixedDelta);
	m_offset.position *= static_cast<double>(remaining);
	m_offset.rotation = glm::slerp(kNoTurn, m_offset.rotation, remaining);
	if (glm::length(m_offset.position) < 1.0e-4 &&
			std::fabs(m_offset.rotation.w) > 1.0f - 1.0e-7f) {
		m_offset = {};
		m_gliding = false;
	}
	body.setVisualOffset(m_offset);
}

void PredictedMotion::acknowledge(uint32_t sequence) {
	while (!m_steps.empty() && m_steps.front().sequence <= sequence) m_steps.pop_front();
}

bool PredictedMotion::reconcile(uint32_t sequence, const PredictedState& truth,
		NetworkInputSource& input, PredictedBody& body, float fixedDelta) {
	while (!m_steps.empty() && m_steps.front().sequence < sequence) m_steps.pop_front();
	PredictedState predicted;
	if (!m_steps.empty() && m_steps.front().sequence == sequence) {
		predicted = std::move(m_steps.front().state);
		m_steps.pop_front();
		if (body.agrees(predicted, truth)) return false;
	}
	// A difference that persists is corrected by one of the next results.
	if (m_debt > 0) return false;
	m_debt = m_steps.size();

	const VisualOffset before = body.shown();
	{
		const RemovalBan ban;
		const ReplayScope replaying(input);
		body.beginReplay(truth, predicted, m_steps.size(), fixedDelta);
		for (Step& step : m_steps) {
			BitReader reader(step.input.bytes.data(), step.input.bytes.size());
			input._apply(reader, fixedDelta);
			body.repeatStep(fixedDelta);
			step.state = body.save();
		}
		body.endReplay();
	}
	body.setVisualOffset({});
	const VisualOffset after = body.shown();
	m_offset.position = before.position - after.position;
	m_offset.rotation = glm::normalize(before.rotation * glm::conjugate(after.rotation));
	// The shorter way around.
	if (m_offset.rotation.w < 0.0f) m_offset.rotation = -m_offset.rotation;
	if (glm::length(m_offset.position) > kLargestGlide) m_offset = {};
	m_gliding = true;
	body.setVisualOffset(m_offset);
	return true;
}

}  // namespace bird
