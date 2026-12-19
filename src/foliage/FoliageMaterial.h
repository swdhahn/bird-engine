#ifndef BIRD_FOLIAGE_MATERIAL_H
#define BIRD_FOLIAGE_MATERIAL_H

#include <memory>
#include <string>

#include "../renders/generic/ShaderMaterial.h"
#include "../util/Constants.h"

namespace bird {

/**
 * A surface-shader material for foliage that also names a vertex hook.
 *
 * The vertex shader defines `FoliageVertex deform(FoliageVertex v,
 * FoliageInstance inst)` between `include/foliage_vertex.glsl` and
 * `include/foliage_main.glsl`; the engine applies density falloff, level of
 * detail selection and dither fades around it, so a custom hook can never
 * break those guarantees. The stock hooks live in
 * `include/foliage_wind.glsl` (`grassSway`, `treeSway`).
 *
 * The fragment shader is a surface shader that includes
 * `include/foliage_surface.glsl`, defines `SurfaceSample surface(SurfaceInput
 * i)`, and ends with `include/foliage_surface_deferred.glsl`. Shadows pair
 * the same vertex hook with the engine's alpha-tested
 * `foliage_shadow.frag`, so shadows sway with the leaves.
 *
 * Foliage materials default to masked (alpha-tested), double-sided
 * surfaces with an alpha cutoff of 0.5.
 */
class FoliageMaterial : public ShaderMaterial {
   public:
	/** The engine's default foliage vertex hook: no deformation. */
	static constexpr const char* kStaticVertexShader = "assets/shaders/foliage_static.vert";
	/** Stock grass hook: bend by height, gusts, interactors and trampling. */
	static constexpr const char* kGrassVertexShader = "assets/shaders/foliage_grass.vert";
	/** Stock tree hook: trunk bend, branch sway and leaf flutter. */
	static constexpr const char* kTreeVertexShader = "assets/shaders/foliage_tree.vert";
	/** The engine's default foliage surface: standard PBR with translucency. */
	static constexpr const char* kDefaultFragmentShader = "assets/shaders/foliage.frag";

	/**
	 * @param vertexShaderPath Asset path of the foliage vertex hook.
	 * @param fragmentShaderPath Asset path of the foliage surface shader.
	 * @throws std::invalid_argument when either path is empty.
	 */
	FoliageMaterial(std::string vertexShaderPath, std::string fragmentShaderPath);
	~FoliageMaterial() override;

	/** Shared-pointer factory. */
	static _ref<FoliageMaterial> create(
			const std::string& vertexShaderPath, const std::string& fragmentShaderPath);

	/** Asset path of the vertex hook. */
	const std::string& getVertexShaderPath() const {
		return m_vertexShaderPath;
	}

   private:
	std::string m_vertexShaderPath;
};

}  // namespace bird

#endif	// BIRD_FOLIAGE_MATERIAL_H
