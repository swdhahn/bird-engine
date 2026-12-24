#ifndef BIRD_TERRAIN_TERRAINMATERIAL_H
#define BIRD_TERRAIN_TERRAINMATERIAL_H

#include <array>
#include <memory>
#include <string>

#include "../renders/generic/ShaderMaterial.h"
#include "../util/Constants.h"
#include "TerrainSplatMap.h"

namespace bird {

/** One splat layer's look. */
struct TerrainLayer {
	/** Optional albedo texture (load with loadColorTexture so it is sRGB). */
	std::shared_ptr<Texture> albedo;
	/**
	 * Asset path of `albedo`, remembered because a Texture does not store
	 * the path it was loaded from. Empty when the layer has no texture file.
	 */
	std::string albedoPath;
	/** Linear color multiplied with the texture (or used alone without one). */
	Vector3 tint{1.0f};
	/** World meters covered by one repeat of the texture. */
	float tiling = 4.0f;
	float roughness = 0.9f;
	float metallic = 0.0f;
};

/**
 * Splat-painted terrain surface: a ShaderMaterial running
 * assets/shaders/terrain.frag, blending four layers by a TerrainSplatMap.
 *
 * The control map uploads lazily: syncControlMap() (called by the terrain
 * component once per frame) re-uploads it only when its revision changed.
 * The first upload sends the whole image; later edits send the dirty
 * rectangle. customParams[kShadingParameter] carries the shading controls
 * documented in assets/shaders/terrain.frag.
 */
class TerrainMaterial : public ShaderMaterial {
   public:
	static constexpr uint32_t kLayerCount = TerrainSplatMap::kLayerCount;
	static constexpr const char* kShaderPath = "assets/shaders/terrain.frag";
	/** customParams index of (heightBlend, triplanarSlope, triplanarWidth, macroStrength). */
	static constexpr uint32_t kShadingParameter = 8;
	/** customParams index of setGroundColors()'s placement. */
	static constexpr uint32_t kPlacementParameter = 9;

	/**
	 * @param controlWidth Width of the splat control map.
	 * @param controlHeight Height of the splat control map. Zero uses controlWidth.
	 * @throws std::invalid_argument on an invalid resolution.
	 */
	explicit TerrainMaterial(uint32_t controlWidth = 512, uint32_t controlHeight = 0);

	/** Shared-pointer factory. */
	static _ref<TerrainMaterial> create(uint32_t controlWidth = 512,
										uint32_t controlHeight = 0);

	/**
	 * Sets one layer's look.
	 *
	 * @throws std::out_of_range when index >= kLayerCount.
	 */
	TerrainMaterial& setLayer(uint32_t index, const TerrainLayer& layer);

	/**
	 * Returns one layer's look.
	 *
	 * @throws std::out_of_range when index >= kLayerCount.
	 */
	const TerrainLayer& getLayer(uint32_t index) const;

	/**
	 * Takes the colors of the first two layers from maps of the world in place
	 * of their tints. A layer with a texture of its own keeps that. Call after
	 * setLayer(), which undoes this for its layer.
	 *
	 * @param maps One repeating texture for each of the layers.
	 * @param placement 1 / width of the maps in meters, and the world X and Z
	 *        where one of their repeats begins.
	 */
	TerrainMaterial& setGroundColors(
			const std::array<std::shared_ptr<Texture>, 2>& maps, const Vector4& placement);

	/** The control map; paint or regenerate it, then let it sync. */
	TerrainSplatMap& getSplatMap() { return m_splatMap; }
	const TerrainSplatMap& getSplatMap() const { return m_splatMap; }

	/** Uploads the control map when it changed since the last upload. */
	void syncControlMap();

	/**
	 * Height-blend sharpness. Zero leaves splat weights unchanged; larger
	 * values exaggerate the noise difference between layers.
	 */
	TerrainMaterial& setHeightBlend(float sharpness);
	float getHeightBlend() const { return m_heightBlend; }

	/** Slope, in degrees, where side projection begins. */
	TerrainMaterial& setTriplanarSlope(float degrees);
	float getTriplanarSlope() const { return m_triplanarSlope; }

	/** Width, in degrees, of the fade from top-down to side projection. */
	TerrainMaterial& setTriplanarWidth(float degrees);
	float getTriplanarWidth() const { return m_triplanarWidth; }

	/**
	 * Strength of the low-frequency albedo variation. Zero leaves the color
	 * unchanged; one multiplies by the full variation.
	 */
	TerrainMaterial& setMacroStrength(float strength);
	float getMacroStrength() const { return m_macroStrength; }

   private:
	void applyShading();
	void uploadControlMap();
	static float requireFinite(float value, const char* what);

	TerrainSplatMap m_splatMap;
	std::array<TerrainLayer, kLayerCount> m_layers;
	std::shared_ptr<Texture> m_control;
	uint64_t m_uploadedRevision = 0;
	float m_heightBlend = 6.0f;
	float m_triplanarSlope = 40.0f;
	float m_triplanarWidth = 18.0f;
	float m_macroStrength = 1.0f;
};

}  // namespace bird

#endif	// BIRD_TERRAIN_TERRAINMATERIAL_H
