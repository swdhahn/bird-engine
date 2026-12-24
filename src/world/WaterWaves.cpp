#include "WaterWaves.h"

#include <cmath>

namespace bird {

namespace {

/** One wave of water.vert: crests per 2048 m along x and z, height in meters. */
struct Swell {
	double x, z, height;
};

constexpr Swell kSwells[] = {{28.0, 14.0, 0.26},
							 {-20.0, 48.0, 0.18},
							 {62.0, 50.0, 0.13},
							 {-96.0, 70.0, 0.10},
							 {150.0, -40.0, 0.07}};

float smooth(float from, float to, float value) {
	const float t = glm::clamp((value - from) / (to - from), 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

}  // namespace

float waveHeight(const WaterSurface& water, float depth, const WorldVector2& position,
				 double seconds) {
	const float sea = glm::clamp(water.sea, 0.0f, 1.0f);
	if (sea <= 0.0f || depth <= 0.0f) return 0.0f;
	double rise = 0.0;
	for (const Swell& swell : kSwells) {
		const double kx = swell.x * glm::two_pi<double>() / 2048.0;
		const double kz = swell.z * glm::two_pi<double>() / 2048.0;
		const double speed = std::sqrt(9.81 * std::hypot(kx, kz));
		rise += swell.height * std::sin(kx * position.x + kz * position.y - speed * seconds);
	}
	const float calm = glm::mix(0.2f, 1.0f, smooth(0.0f, glm::mix(0.6f, 4.0f, sea), depth));
	return sea * calm * static_cast<float>(rise);
}

}  // namespace bird
