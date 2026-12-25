#include "FogFrame.h"

#include <cmath>

namespace bird::fog {

namespace {

/** Speed of the density pattern in a wind of strength 1, in m/s. */
constexpr double kDriftSpeed = 2.0;
/** Moving farther than this between frames counts as a cut to another view. */
constexpr double kCutDistance = 20.0;

/** How far the pattern moves in a frame. */
WorldVector3 driftStep(const WorldEnvironment& environment, float seconds) {
	const WorldVector3 wind(environment.windDirection.x, 0.0, environment.windDirection.z);
	const double length = glm::length(wind);
	const double step = kDriftSpeed * environment.windStrength * seconds;
	if (!std::isfinite(length) || length < 1.0e-5 || !std::isfinite(step)) return WorldVector3(0.0);
	return wind * (step / length);
}

}  // namespace

const WorldVector3& FrameTracker::advance(const WorldEnvironment& environment, float seconds) {
	m_drift += driftStep(environment, seconds);
	return m_drift;
}

bool FrameTracker::isCut(const FogFrameInfo& frame) {
	const WorldVector3 position = frame.renderOrigin + WorldVector3(frame.cameraPosition);
	const bool cut =
			frame.camera != m_camera || glm::length(position - m_cameraPosition) > kCutDistance;
	m_camera = frame.camera;
	m_cameraPosition = position;
	return cut;
}

}  // namespace bird::fog
