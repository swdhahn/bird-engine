#include "PredictedMotion.h"

#include <cmath>

#include "../../scene/WorldObject.h"

namespace bird {
namespace {

/** Two seconds of steps; a link this far behind times out soon. */
constexpr size_t kMaxSteps = 120;
constexpr double kPositionTolerance = 0.005;
constexpr float kVelocityTolerance = 0.05f;
constexpr float kRotationTolerance = 1.0e-5f;
/** A larger correction is a teleport and shows at once. */
constexpr double kLargestGlide = 2.0;
constexpr double kGlideRate = 12.0;

bool agrees(const CharacterState& left, const CharacterState& right) {
	return glm::length(left.position - right.position) <= kPositionTolerance &&
		   glm::length(left.velocity - right.velocity) <= kVelocityTolerance &&
		   glm::length(left.knockback - right.knockback) <= kVelocityTolerance &&
		   1.0f - std::fabs(glm::dot(left.rotation, right.rotation)) <= kRotationTolerance;
}

/** Marks a replay for as long as it lasts, exceptions included. */
class ReplayScope {
   public:
	explicit ReplayScope(NetworkInputComponent& input) : m_input(input) {
		m_input._setReplaying(true);
	}
	~ReplayScope() {
		m_input._setReplaying(false);
	}
	ReplayScope(const ReplayScope&) = delete;
	ReplayScope& operator=(const ReplayScope&) = delete;

   private:
	NetworkInputComponent& m_input;
};

}  // namespace

uint32_t PredictedMotion::begin(const NetInput& input) {
	if (m_steps.size() == kMaxSteps) m_steps.pop_front();
	m_steps.push_back({++m_sequence, input, {}});
	return m_sequence;
}

void PredictedMotion::finish(CharacterControllerComponent& character, float fixedDelta) {
	if (!m_steps.empty()) m_steps.back().state = character.saveState();
	if (m_visualOffset == WorldVector3(0.0)) return;
	m_visualOffset *= std::exp(-kGlideRate * fixedDelta);
	if (glm::length(m_visualOffset) < 1.0e-4) m_visualOffset = WorldVector3(0.0);
	character._setVisualOffset(m_visualOffset);
}

void PredictedMotion::acknowledge(uint32_t sequence) {
	while (!m_steps.empty() && m_steps.front().sequence <= sequence) m_steps.pop_front();
}

bool PredictedMotion::reconcile(uint32_t sequence, const CharacterState& truth,
		NetworkInputComponent& input, CharacterControllerComponent& character, float fixedDelta) {
	while (!m_steps.empty() && m_steps.front().sequence < sequence) m_steps.pop_front();
	if (!m_steps.empty() && m_steps.front().sequence == sequence) {
		const bool correct = agrees(m_steps.front().state, truth);
		m_steps.pop_front();
		if (correct) return false;
	}

	const WorldVector3 shown = character.getInterpolatedPosition();
	character.restoreState(truth);
	{
		const ReplayScope replaying(input);
		for (Step& step : m_steps) {
			BitReader reader(step.input.bytes.data(), step.input.bytes.size());
			input._apply(reader, fixedDelta);
			character._resimulate(fixedDelta);
			step.state = character.saveState();
		}
	}
	character._setVisualOffset(WorldVector3(0.0));
	m_visualOffset = shown - character.getInterpolatedPosition();
	if (glm::length(m_visualOffset) > kLargestGlide) m_visualOffset = WorldVector3(0.0);
	character._setVisualOffset(m_visualOffset);
	return true;
}

}  // namespace bird
