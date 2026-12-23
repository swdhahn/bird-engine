#ifndef BIRD_TERRAIN_TERRAINSPLATMAP_H
#define BIRD_TERRAIN_TERRAINSPLATMAP_H

#include <array>
#include <cstdint>
#include <vector>

#include "../util/Constants.h"
#include "../util/Math.h"

namespace bird {

class HeightField;

/**
 * Where one splat layer appears when a control map is generated from the
 * terrain shape. A texel's weight for the layer is 1 inside both ranges and
 * fades to 0 over `blend` outside them; weights are then normalized.
 */
struct TerrainSplatRule {
	float minHeight = -1.0e9f;
	float maxHeight = 1.0e9f;
	/** Slope range in degrees from horizontal (0 flat .. 90 vertical). */
	float minSlope = 0.0f;
	float maxSlope = 90.0f;
	/** Fade width in meters (height) and degrees (slope). */
	float blend = 4.0f;
	/** Scales the layer's weight before normalization (0 disables it). */
	float strength = 1.0f;
};

/**
 * The terrain's splat control map: per texel, the blend weights of up to
 * four material layers (RGBA = layers 0..3), always normalized to sum 1.
 * It spans the whole terrain (uv 0..1). Painting and generation run on the
 * CPU; the material uploads the pixels when getRevision() changes.
 */
class TerrainSplatMap {
   public:
	static constexpr uint32_t kLayerCount = 4;

	/**
	 * Creates a map filled entirely with layer 0.
	 *
	 * @throws std::invalid_argument when either dimension is 0 or above 8192.
	 */
	TerrainSplatMap(uint32_t width, uint32_t height);

	uint32_t getWidth() const { return m_width; }
	uint32_t getHeight() const { return m_height; }

	/**
	 * Sets every texel to one layer.
	 *
	 * @throws std::out_of_range when layer >= kLayerCount.
	 */
	void fill(uint32_t layer);

	/**
	 * Blends a round brush toward one layer. The radius is the same in both
	 * map axes, so the brush is a circle in UV and an ellipse in meters on a
	 * non-square terrain. Prefer the Vector2 overload for a world-space circle.
	 *
	 * @param uv Brush center in map space (0..1 across the terrain).
	 * @param radius Brush radius in map space (> 0).
	 * @param layer Target layer.
	 * @param strength 0 (no change) .. 1 (fully the layer at the center);
	 *        the brush falls off smoothly to its rim.
	 * @throws std::out_of_range when layer >= kLayerCount.
	 * @throws std::invalid_argument on a non-positive radius.
	 */
	void paint(const Vector2& uv, float radius, uint32_t layer, float strength);

	/**
	 * Blends an elliptical brush. `radiusUv` is the radius along U and V,
	 * so a world-space circle passes `(meters / sizeX, meters / sizeZ)`.
	 *
	 * @throws std::out_of_range when layer >= kLayerCount.
	 * @throws std::invalid_argument when either radius is non-positive.
	 */
	BIRD_NO_EXPORT void paint(const Vector2& uv, const Vector2& radiusUv, uint32_t layer,
							  float strength);

	/**
	 * Inclusive texel rectangle edited since the last clearDirty().
	 *
	 * @return False when the map is clean.
	 */
	BIRD_NO_EXPORT bool peekDirty(uint32_t& x0, uint32_t& y0, uint32_t& x1,
								  uint32_t& y1) const;

	/** Forgets the dirty rectangle without changing pixels or the revision. */
	BIRD_NO_EXPORT void clearDirty();

	/**
	 * Replaces every texel. The buffer is RGBA8, row-major, and must match
	 * the map's dimensions. Marks the whole map dirty.
	 *
	 * @throws std::invalid_argument when the byte count differs.
	 */
	BIRD_NO_EXPORT void replacePixels(const std::vector<uint8_t>& pixels);

	/**
	 * Sets where a layer appears in generateFromRules(). By default layer 0
	 * covers everything and the other layers are disabled (strength 0).
	 *
	 * @throws std::out_of_range when layer >= kLayerCount.
	 */
	void setRule(uint32_t layer, const TerrainSplatRule& rule);

	/**
	 * Returns a layer's generation rule.
	 *
	 * @throws std::out_of_range when layer >= kLayerCount.
	 */
	const TerrainSplatRule& getRule(uint32_t layer) const;

	/**
	 * Regenerates every texel from the terrain's heights and slopes using
	 * the layer rules. Texels where no rule applies fall back to layer 0.
	 */
	void generateFromRules(const HeightField& field);

	/** Normalized layer weights the rules give a height and slope; layer 0 when none applies. */
	BIRD_NO_EXPORT static Vector4 weightsFromRules(
			const std::array<TerrainSplatRule, kLayerCount>& rules, float height,
			float slopeDegrees);

	/** Writes normalized weights as four bytes that sum to exactly 255. */
	BIRD_NO_EXPORT static void quantize(const Vector4& weights, uint8_t* texel);

	/** Normalized weights of texel (x, y), clamped to the map. */
	Vector4 getWeights(uint32_t x, uint32_t y) const;

	/** RGBA8 pixels, row-major (y * width + x), y = 0 at uv.v = 0. */
	BIRD_NO_EXPORT const std::vector<uint8_t>& getPixels() const { return m_pixels; }

	/** Increments on every change; consumers re-upload when it differs. */
	uint64_t getRevision() const { return m_revision; }

   private:
	void store(size_t texel, const Vector4& weights);
	static uint32_t requireLayer(uint32_t layer);

	void markDirty(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1);

	uint32_t m_width;
	uint32_t m_height;
	std::vector<uint8_t> m_pixels;
	std::array<TerrainSplatRule, kLayerCount> m_rules;
	uint64_t m_revision = 1;
	bool m_dirty = false;
	uint32_t m_dirtyX0 = 0;
	uint32_t m_dirtyY0 = 0;
	uint32_t m_dirtyX1 = 0;
	uint32_t m_dirtyY1 = 0;
};

}  // namespace bird

#endif	// BIRD_TERRAIN_TERRAINSPLATMAP_H
