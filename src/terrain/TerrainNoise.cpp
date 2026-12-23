#include "TerrainNoise.h"

#include <cmath>
#include <numeric>
#include <stdexcept>
#include <string>

namespace bird {

namespace {

float fade(float t) {
	return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

float lerp(float a, float b, float t) {
	return a + t * (b - a);
}

/** Dot product of one of eight unit-ish gradients with (x, z). */
float gradientDot(uint8_t hash, float x, float z) {
	switch (hash & 7u) {
		case 0: return x + z;
		case 1: return x - z;
		case 2: return -x + z;
		case 3: return -x - z;
		case 4: return x;
		case 5: return -x;
		case 6: return z;
		default: return -z;
	}
}

uint64_t mixBits(uint64_t z) {
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
	return z ^ (z >> 31);
}

/** splitmix64 step: a portable, well-mixed seeded sequence. */
uint64_t nextRandom(uint64_t& state) {
	return mixBits(state += 0x9E3779B97F4A7C15ull);
}

/** Gradient noise whose lattice is hashed instead of tabulated, so it never repeats. */
float hashedGradient(double x, double z, uint64_t seed) {
	const double fx = std::floor(x), fz = std::floor(z);
	const uint64_t xi = static_cast<uint64_t>(static_cast<int64_t>(fx));
	const uint64_t zi = static_cast<uint64_t>(static_cast<int64_t>(fz));
	const float dx = static_cast<float>(x - fx), dz = static_cast<float>(z - fz);
	const auto corner = [&](uint64_t cx, uint64_t cz) {
		const uint64_t hash = mixBits(mixBits((xi + cx) * 0x9E3779B97F4A7C15ull ^ seed) + zi + cz);
		return gradientDot(static_cast<uint8_t>(hash >> 56), dx - static_cast<float>(cx),
				dz - static_cast<float>(cz));
	};
	const float u = fade(dx), v = fade(dz);
	return lerp(lerp(corner(0, 0), corner(1, 0), u), lerp(corner(0, 1), corner(1, 1), u), v);
}

void require(bool condition, const char* message) {
	if (!condition) throw std::invalid_argument(std::string("TerrainNoise: ") + message);
}

}  // namespace

TerrainNoise::TerrainNoise(const TerrainNoiseSettings& settings) : m_settings(settings) {
	require(settings.octaves >= 1 && settings.octaves <= 16, "octaves must be in [1, 16]");
	require(settings.frequency > 0.0f && std::isfinite(settings.frequency),
			"frequency must be positive");
	require(settings.lacunarity > 1.0f && std::isfinite(settings.lacunarity),
			"lacunarity must exceed 1");
	require(settings.gain > 0.0f && settings.gain < 1.0f, "gain must be in (0, 1)");
	require(std::isfinite(settings.amplitude) && std::isfinite(settings.baseHeight),
			"amplitude and baseHeight must be finite");

	// Fisher-Yates shuffle with a seeded generator (std::shuffle's output is
	// implementation-defined, which would make terrain differ per platform).
	std::array<uint8_t, 256> table{};
	std::iota(table.begin(), table.end(), static_cast<uint8_t>(0));
	uint64_t state = settings.seed;
	for (size_t i = table.size() - 1; i > 0; i--) {
		const size_t j = static_cast<size_t>(nextRandom(state) % (i + 1));
		std::swap(table[i], table[j]);
	}
	for (size_t i = 0; i < m_permutation.size(); i++) m_permutation[i] = table[i & 255];

	// Normalize the octave sum so the output spans about +-amplitude.
	float total = 0.0f, octaveAmplitude = 1.0f;
	for (uint32_t i = 0; i < settings.octaves; i++) {
		total += octaveAmplitude;
		octaveAmplitude *= settings.gain;
	}
	m_normalization = 1.0f / total;
}

float TerrainNoise::gradient(float x, float z) const {
	const float fx = std::floor(x), fz = std::floor(z);
	const int32_t xi = static_cast<int32_t>(fx) & 255;
	const int32_t zi = static_cast<int32_t>(fz) & 255;
	const float dx = x - fx, dz = z - fz;
	const uint8_t aa = m_permutation[m_permutation[xi] + zi];
	const uint8_t ab = m_permutation[m_permutation[xi] + zi + 1];
	const uint8_t ba = m_permutation[m_permutation[xi + 1] + zi];
	const uint8_t bb = m_permutation[m_permutation[xi + 1] + zi + 1];
	const float u = fade(dx), v = fade(dz);
	return lerp(lerp(gradientDot(aa, dx, dz), gradientDot(ba, dx - 1.0f, dz), u),
				lerp(gradientDot(ab, dx, dz - 1.0f), gradientDot(bb, dx - 1.0f, dz - 1.0f), u),
				v);
}

template <typename Real, typename Gradient>
float TerrainNoise::sumOctaves(Real x, Real z, Gradient&& gradientAt) const {
	float sum = 0.0f;
	Real frequency = m_settings.frequency;
	float octaveAmplitude = 1.0f;
	for (uint32_t i = 0; i < m_settings.octaves; i++) {
		// A per-octave offset decorrelates octaves sharing the lattice origin.
		const float offset = 17.31f * static_cast<float>(i);
		float n = gradientAt(x * frequency + offset, z * frequency - offset, i);
		if (m_settings.ridged) {
			n = 1.0f - std::abs(n);
			n = n * n * 2.0f - 1.0f;
		}
		sum += n * octaveAmplitude;
		frequency *= m_settings.lacunarity;
		octaveAmplitude *= m_settings.gain;
	}
	return m_settings.baseHeight + sum * m_normalization * m_settings.amplitude;
}

float TerrainNoise::sample(float x, float z) const {
	return sumOctaves(x, z, [this](float u, float v, uint32_t) { return gradient(u, v); });
}

float TerrainNoise::sampleWorld(double x, double z) const {
	const uint64_t seed = static_cast<uint64_t>(m_settings.seed) << 32;
	return sumOctaves(x, z, [seed](double u, double v, uint32_t octave) {
		return hashedGradient(u, v, mixBits(seed | octave));
	});
}

}  // namespace bird
