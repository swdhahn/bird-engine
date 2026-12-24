#ifndef BIRD_TERRAIN_HEIGHTFIELD_H
#define BIRD_TERRAIN_HEIGHTFIELD_H

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../util/Constants.h"
#include "../util/Math.h"
#include "../util/Memory.hpp"
#include "TerrainNoise.h"

namespace bird {

/** Closest intersection of a ray with the full-resolution heightfield. */
struct HeightFieldHit {
	WorldVector3 position{0.0};
	/** Triangle normal from the mesh winding, which faces upward. */
	Vector3 normal{0.0f, 1.0f, 0.0f};
	/** Distance along the normalized ray, in meters. */
	float distance = 0.0f;
};

/**
 * Inclusive sample rectangle touched since the last takeDirtyRegion().
 * Engine-internal: gameplay edits go through setSample.
 */
struct BIRD_NO_EXPORT HeightDirtyRegion {
	uint32_t x0 = 0;
	uint32_t z0 = 0;
	uint32_t x1 = 0;
	uint32_t z1 = 0;
};

/**
 * A regular grid of terrain heights in meters: the single source of truth
 * the terrain meshes, colliders, navmesh and height queries all read.
 *
 * Sample (x, z) sits at local position (x * spacing, height, z * spacing);
 * the grid spans [0, (width - 1) * spacing] x [0, (depth - 1) * spacing].
 * Queries outside the grid clamp to its edge.
 */
class HeightField {
   public:
	/**
	 * Creates a flat field.
	 *
	 * @param width Samples along X (>= 2).
	 * @param depth Samples along Z (>= 2).
	 * @param spacing Meters between neighboring samples (> 0).
	 * @param height Initial height of every sample, in meters.
	 * @throws std::invalid_argument on a dimension below 2 or a
	 *         non-positive spacing.
	 */
	HeightField(uint32_t width, uint32_t depth, float spacing, float height = 0.0f);

	/**
	 * Fills a field with seeded fractal noise (TerrainNoise).
	 *
	 * @throws std::invalid_argument as the constructor, or on invalid noise
	 *         settings.
	 */
	static _ref<HeightField> generate(uint32_t width, uint32_t depth, float spacing,
									  const TerrainNoiseSettings& noise);

	/**
	 * Loads a heightmap baked by BuildTools from a 16-bit grayscale PNG
	 * named <name>.height.png. Sample values map linearly from
	 * [0, 65535] to [baseHeight, baseHeight + heightScale].
	 *
	 * @param path Asset path of the source PNG (".bird" is appended).
	 * @throws std::runtime_error when the bake is missing or malformed.
	 */
	static _ref<HeightField> loadHeightmap(const std::string& path, float spacing,
										   float heightScale, float baseHeight = 0.0f);

	/** Builds a field from normalized 16-bit samples (see loadHeightmap). */
	BIRD_NO_EXPORT static _ref<HeightField> fromNormalized(
		const std::vector<uint16_t>& samples, uint32_t width, uint32_t depth,
		float spacing, float heightScale, float baseHeight);

	/**
	 * Builds a field from heights in meters, row-major (z * width + x).
	 * @throws std::invalid_argument unless there are width * depth samples.
	 */
	BIRD_NO_EXPORT static _ref<HeightField> fromSamples(
			std::vector<float> samples, uint32_t width, uint32_t depth, float spacing);

	/**
	 * Gives a world tile the samples just outside its grid, so normals along
	 * its edges match the neighboring tile's. Layout: row z = -1 and row
	 * z = depth (x from -1 to width), then column x = -1 and column x = width.
	 *
	 * @throws std::invalid_argument when the count does not surround the grid.
	 */
	BIRD_NO_EXPORT void setApron(std::vector<float> samples);

	uint32_t getWidth() const { return m_width; }
	uint32_t getDepth() const { return m_depth; }
	float getSpacing() const { return m_spacing; }
	/** World extent along X and Z, in meters. */
	float getSizeX() const { return (m_width - 1) * m_spacing; }
	float getSizeZ() const { return (m_depth - 1) * m_spacing; }

	/** Height of sample (x, z), clamped to the grid (and its apron, when set). */
	float getSample(int32_t x, int32_t z) const;

	/**
	 * Sets sample (x, z) and records the sample as dirty.
	 *
	 * @throws std::out_of_range outside the grid.
	 */
	void setSample(uint32_t x, uint32_t z, float height);

	/**
	 * Closest hit of a ray against the two triangles of every grid cell.
	 * The direction is normalized internally. A hit from either side counts,
	 * and the result matches the full-resolution surface rather than a
	 * coarse level of detail.
	 *
	 * @param origin Ray start, in the field's local space.
	 * @param direction Ray direction; the length is ignored.
	 * @param maxDistance Maximum distance along the normalized ray, in meters.
	 * @return The closest hit, or nullopt when the ray misses.
	 * @throws std::invalid_argument for a zero direction or a non-positive
	 *         maxDistance.
	 */
	std::optional<HeightFieldHit> raycast(const Vector3& origin, const Vector3& direction,
										  float maxDistance) const;

	/** Increments on every setSample. Consumers rebuild when it changes. */
	BIRD_NO_EXPORT uint64_t getRevision() const { return m_revision; }

	/**
	 * Copies and clears the dirty sample rectangle.
	 *
	 * @return False when nothing changed since the previous take.
	 */
	BIRD_NO_EXPORT bool takeDirtyRegion(HeightDirtyRegion& region);

	/** Bilinearly interpolated height at local position (x, z). */
	float getHeightAt(float x, float z) const;

	/** Unit surface normal at local position (x, z), from central differences. */
	Vector3 getNormalAt(float x, float z) const;

	/** Unit normal at sample (x, z), from its neighbors (central differences). */
	Vector3 getSampleNormal(int32_t x, int32_t z) const;

	/** Lowest and highest sample, in meters. */
	float getMinHeight() const;
	float getMaxHeight() const;

	/** Row-major samples (z * width + x), in meters. */
	BIRD_NO_EXPORT const std::vector<float>& getSamples() const { return m_heights; }

   private:
	void markDirty(uint32_t x, uint32_t z);

	uint32_t m_width;
	uint32_t m_depth;
	float m_spacing;
	std::vector<float> m_heights;
	std::vector<float> m_apron;
	uint64_t m_revision = 0;
	bool m_dirty = false;
	uint32_t m_dirtyX0 = 0;
	uint32_t m_dirtyZ0 = 0;
	uint32_t m_dirtyX1 = 0;
	uint32_t m_dirtyZ1 = 0;
};

}  // namespace bird

#endif	// BIRD_TERRAIN_HEIGHTFIELD_H
