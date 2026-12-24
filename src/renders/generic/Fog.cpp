#include "Fog.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace bird::fog {

namespace {

constexpr float kLargestDensity = 10.0f;
constexpr float kSmallestFalloff = 0.01f;
constexpr float kFarthestDistance = 2000.0f;
/** Noise cells after which the density pattern repeats (hash in fog_scatter.frag). */
constexpr double kNoisePeriod = 256.0;
/** The pattern must also repeat when the wrapped render origin does. */
constexpr double kOriginPeriod = 65536.0;

/** Clamps a setting; values that are not finite become the fallback. */
float clean(float value, float low, float high, float fallback) {
	return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

Vector3 cleanColor(const Vector3& color) {
	return Vector3(clean(color.x, 0.0f, 1.0e4f, 0.0f), clean(color.y, 0.0f, 1.0e4f, 0.0f),
			clean(color.z, 0.0f, 1.0e4f, 0.0f));
}

const LightSnapshot* brightestSun(const std::vector<LightSnapshot>& lights) {
	const LightSnapshot* brightest = nullptr;
	const auto strength = [](const LightSnapshot& light) {
		return light.intensity * std::max({light.color.x, light.color.y, light.color.z});
	};
	for (const LightSnapshot& light : lights) {
		if (light.type != LightType::Directional || light.intensity <= 0.0f) continue;
		if (brightest == nullptr || strength(light) > strength(*brightest)) brightest = &light;
	}
	return brightest;
}

/** Integral over height of min(1, exp(-rate * height)); zero at height 0. */
float heightIntegral(float height, float rate) {
	return height < 0.0f ? height : (1.0f - std::exp(-rate * height)) / rate;
}

}  // namespace

GridSize gridSize(VolumetricFogQuality quality) {
	switch (quality) {
		case VolumetricFogQuality::Low:
			return {80, 45, 32};
		case VolumetricFogQuality::High:
			return {240, 135, 96};
		case VolumetricFogQuality::Medium:
		default:
			return {160, 90, 64};
	}
}

bool isDrawn(const WorldEnvironment& environment) {
	return environment.fogEnabled && environment.debugView == 0;
}

bool wantsVolumetric(const WorldEnvironment& environment, bool supported, bool embedded) {
	if (!isDrawn(environment) || !supported) return false;
	switch (environment.volumetricFogMode) {
		case VolumetricFogMode::On:
			return true;
		case VolumetricFogMode::Automatic:
			return !embedded;
		case VolumetricFogMode::Off:
		default:
			return false;
	}
}

FogUBOData resolve(const WorldEnvironment& environment, const std::vector<LightSnapshot>& lights,
		const FrameContext& context) {
	FogUBOData fog{};
	if (!isDrawn(environment)) return fog;
	const WorldEnvironment defaults;
	fog.color = Vector4(cleanColor(environment.fogColor),
			context.hasSky ? clean(environment.fogSkyBlend, 0.0f, 1.0f, 0.0f) : 0.0f);
	// Subtracted in double precision: both may be millions of meters.
	const double height = std::isfinite(environment.fogHeight) ? environment.fogHeight : 0.0;
	const float falloff = clean(
			environment.fogHeightFalloff, kSmallestFalloff, 1.0e6f, defaults.fogHeightFalloff);
	fog.density = Vector4(clean(environment.fogDensity, 0.0f, kLargestDensity, 0.0f),
			clean(environment.fogHeightDensity, 0.0f, kLargestDensity, 0.0f),
			static_cast<float>(height - context.renderOrigin.y), std::log(2.0f) / falloff);
	fog.shape = Vector4(clean(environment.fogStart, 0.0f, 1.0e6f, 0.0f),
			clean(environment.fogMaxOpacity, 0.0f, 1.0f, 1.0f),
			clean(environment.fogSkyAmount, 0.0f, 1.0f, defaults.fogSkyAmount),
			clean(environment.fogAnisotropy, -0.9f, 0.9f, 0.0f));
	const float sunScattering = clean(environment.fogSunScattering, 0.0f, 100.0f, 0.0f);
	fog.sunColor = Vector4(0.0f, 0.0f, 0.0f, sunScattering);
	if (const LightSnapshot* sun = brightestSun(lights)) {
		fog.sunColor = Vector4(sun->color * (sun->intensity * sunScattering), sunScattering);
		fog.sunDirection = Vector4(-glm::normalize(sun->direction), 0.0f);
	}
	const GridSize size = gridSize(environment.volumetricFogQuality);
	fog.grid = Vector4(clean(environment.volumetricFogDistance, 1.0f, kFarthestDistance,
							   defaults.volumetricFogDistance),
			context.volumetric ? 1.0f : 0.0f, static_cast<float>(size.depth), 1.0f);

	// A whole number of noise periods fits the render origin's own period, so
	// the pattern has no seam anywhere in the world.
	const double scale = clean(
			environment.volumetricFogNoiseScale, 0.5f, 256.0f, defaults.volumetricFogNoiseScale);
	const double frequency = std::max(1.0, std::round(kOriginPeriod / (scale * kNoisePeriod))) *
							 kNoisePeriod / kOriginPeriod;
	const WorldVector3 offset =
			glm::mod((context.renderOrigin - context.drift) * frequency, kNoisePeriod);
	fog.noise = Vector4(clean(environment.volumetricFogNoise, 0.0f, 1.0f, 0.0f),
			static_cast<float>(frequency), 0.0f, 0.0f);
	fog.noiseOffset = Vector4(Vector3(offset), 0.0f);
	return fog;
}

float opticalDepth(const FogUBOData& fog, float eyeHeight, float slope, float from, float to) {
	const float length = to - from;
	if (length <= 0.0f) return 0.0f;
	const float rate = fog.density.w;
	const float low = eyeHeight + slope * from - fog.density.z;
	const float high = eyeHeight + slope * to - fog.density.z;
	const float rise = high - low;
	// A nearly level ray would divide by almost nothing; its middle serves.
	const float mean = std::abs(rise) > 0.05f
							   ? (heightIntegral(high, rate) - heightIntegral(low, rate)) / rise
							   : std::exp(-rate * std::max(0.5f * (low + high), 0.0f));
	return length * (fog.density.x + fog.density.y * mean);
}

float sliceDepth(float boundary, float sliceCount, float distance) {
	const float fraction = boundary / sliceCount;
	return distance * fraction * fraction;
}

FogVolumesUBOData buildVolumesBlock(const std::vector<VolumeSnapshot>& volumes,
		const Vector3& cameraPosition, const Frustum& frustum, float distance) {
	std::vector<std::pair<float, const VolumeSnapshot*>> nearest;
	for (const VolumeSnapshot& volume : volumes) {
		if (volume.density <= 0.0f) continue;
		const float radius = glm::length(volume.halfSize);
		const float gap = glm::length(volume.position - cameraPosition) - radius;
		if (gap > distance || !frustum.intersectsSphere(volume.position, radius)) continue;
		nearest.emplace_back(gap, &volume);
	}
	std::stable_sort(nearest.begin(), nearest.end(),
			[](const auto& a, const auto& b) { return a.first < b.first; });
	if (nearest.size() > MAX_FOG_VOLUMES) nearest.resize(MAX_FOG_VOLUMES);

	FogVolumesUBOData block{};
	for (const auto& entry : nearest) {
		const VolumeSnapshot& volume = *entry.second;
		GpuFogVolume& gpu = block.volumes[block.counts[0]++];
		// Rows of the inverse rigid transform: world to volume space.
		const Matrix3 axes = glm::mat3_cast(volume.rotation);
		for (int row = 0; row < 3; row++) {
			gpu.worldToLocal[row] = Vector4(axes[row], -glm::dot(axes[row], volume.position));
		}
		gpu.halfSizeShape = Vector4(volume.halfSize, volume.sphere ? 1.0f : 0.0f);
		gpu.colorDensity = Vector4(volume.color, volume.density);
		gpu.params = Vector4(std::max(volume.edgeSoftness, 1.0e-3f),
				volume.heightFalloff > 0.0f ? std::log(2.0f) / volume.heightFalloff : 0.0f, 0.0f,
				0.0f);
	}
	return block;
}

}  // namespace bird::fog
