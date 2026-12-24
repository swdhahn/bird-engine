#ifndef BIRD_TERRAIN_TERRAINNOISE_H
#define BIRD_TERRAIN_TERRAINNOISE_H

#include <array>
#include <cstdint>

namespace bird {

/** Fractal (fBm) noise parameters for procedural terrain heights. */
struct TerrainNoiseSettings {
	/** Same seed, same terrain on every platform. */
	uint32_t seed = 1337;
	/** Layers of detail summed together (1..16). */
	uint32_t octaves = 6;
	/** Feature frequency of the first octave, in cycles per meter (> 0). */
	float frequency = 0.005f;
	/** Frequency multiplier per octave (> 1). */
	float lacunarity = 2.0f;
	/** Amplitude multiplier per octave, in (0, 1). */
	float gain = 0.5f;
	/** Height range of the summed noise, in meters: output spans about +-amplitude. */
	float amplitude = 40.0f;
	/** Constant added to every height, in meters. */
	float baseHeight = 0.0f;
	/**
	 * Ridged noise (1 - |n|, squared) instead of smooth noise: sharp crests
	 * and valleys, useful for mountains.
	 */
	bool ridged = false;
};

/**
 * Seeded 2D gradient (Perlin) noise summed over octaves. Deterministic and
 * free of global state, so generation can run on any thread.
 */
class TerrainNoise {
   public:
	/**
	 * @throws std::invalid_argument on out-of-range settings.
	 */
	explicit TerrainNoise(const TerrainNoiseSettings& settings);

	/** Fractal height at world position (x, z), in meters. */
	float sample(float x, float z) const;

	/**
	 * As sample(), for unbounded worlds: precise far from the origin, and
	 * never repeating (sample() repeats every 256 lattice cells). The two
	 * functions produce different landscapes for the same seed.
	 */
	float sampleWorld(double x, double z) const;

	/** Single-octave gradient noise at (x, z), roughly in [-1, 1]. */
	float gradient(float x, float z) const;

	const TerrainNoiseSettings& getSettings() const { return m_settings; }

   private:
	template <typename Real, typename Gradient>
	float sumOctaves(Real x, Real z, Gradient&& gradientAt) const;

	TerrainNoiseSettings m_settings;
	float m_normalization = 1.0f;
	std::array<uint8_t, 512> m_permutation{};
};

}  // namespace bird

#endif	// BIRD_TERRAIN_TERRAINNOISE_H
