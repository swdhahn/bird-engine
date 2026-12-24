#ifndef BIRD_SHADERMATERIAL_H
#define BIRD_SHADERMATERIAL_H

#include <memory>
#include <string>

#include "../../util/Constants.h"
#include "Material.h"

namespace bird {

/**
 * A material drawn by a user-written surface shader instead of the
 * engine's standard PBR shader.
 *
 * The fragment shader defines `SurfaceSample surface(SurfaceInput i)` and
 * then includes exactly one entry point:
 *
 * - `include/surface_deferred.glsl` for opaque, lit materials (the default
 *   domain and blend mode): the result is written to the G-buffer and lit
 *   by the deferred lights, shadows and image-based lighting.
 * - `include/surface_forward.glsl` for materials the forward pass draws
 *   (MaterialDomain::Unlit, a transparent or additive blend mode, or
 *   setForceForward(true)): the result is shaded per pixel with the same
 *   lights and written as one color.
 *
 * `include/custom_material.glsl` (pulled in by both entry points) provides
 * the interpolated inputs, the engine's globals, `customParams[16]` and the
 * samplers `customTexture0` to `customTexture4`; `standardSurface(i)`
 * returns the standard PBR sample of the Material properties when a shader
 * only wants to adjust it. The vertex stage is the engine's own (rigid or
 * skinned) unless setVertexShader() names another, and shadows use the
 * standard depth path.
 *
 * Shaders live under assets/ and are baked by BuildTools like the engine's
 * own; debug builds hot-reload them.
 */
class ShaderMaterial : public Material {
   public:
	/** Number of vec4 values available as customParams[] in the shader. */
	static constexpr uint32_t kParameterCount = CUSTOM_MATERIAL_PARAMETER_COUNT;
	/** Number of textures available as customTexture0..4 in the shader. */
	static constexpr uint32_t kTextureCount =
		static_cast<uint32_t>(TextureSlot::Count);

	/**
	 * @param fragmentShaderPath Asset path of the surface shader, e.g.
	 *        "assets/shaders/water.frag".
	 * @throws std::invalid_argument when the path is empty.
	 */
	explicit ShaderMaterial(std::string fragmentShaderPath);
	~ShaderMaterial() override;

	/** Shared-pointer factory, mirroring Material::create(). */
	static _ref<ShaderMaterial> create(const std::string& fragmentShaderPath);

	/** Returns the surface shader's asset path. */
	const std::string& getFragmentShaderPath() const { return m_fragmentShaderPath; }

	/**
	 * Replaces the vertex stage of rigid meshes, to move their vertices. The
	 * shader includes `include/mesh_vertex.glsl` and writes all of its outputs.
	 * Culling and shadows still use the mesh as it was made.
	 *
	 * @param path Asset path, e.g. "assets/shaders/water.vert".
	 * @throws std::invalid_argument when the path is empty.
	 */
	ShaderMaterial& setVertexShader(const std::string& path);

	/** Returns the asset path of the vertex stage of rigid meshes. */
	const std::string& getVertexShaderPath() const { return m_vertexShaderPath; }

	/**
	 * Sets customParams[index] in the shader.
	 *
	 * @throws std::out_of_range when index >= kParameterCount.
	 */
	ShaderMaterial& setParameter(uint32_t index, const Vector4& value);

	/**
	 * Returns customParams[index].
	 *
	 * @throws std::out_of_range when index >= kParameterCount.
	 */
	const Vector4& getParameter(uint32_t index) const;

	/**
	 * Binds a texture to customTexture<unit> in the shader. The units share
	 * storage with the standard TextureSlot values (unit 0 is BaseColor), so
	 * standardSurface() treats them as those slots.
	 *
	 * @throws std::out_of_range when unit >= kTextureCount.
	 */
	ShaderMaterial& setCustomTexture(uint32_t unit, std::shared_ptr<Texture> texture);

	/**
	 * Returns the texture bound to customTexture<unit>, or nullptr.
	 *
	 * @throws std::out_of_range when unit >= kTextureCount.
	 */
	const std::shared_ptr<Texture>& getCustomTexture(uint32_t unit) const;

	/** Returns the packed parameter block uploaded to the GPU. */
	BIRD_NO_EXPORT const CustomMaterialUBOData& getParameterBlock() const {
		return m_parameters;
	}

	/** Loads (once) the program pairing the engine vertex stage with this shader. */
	BIRD_NO_EXPORT Shader* getSurfaceProgram(bool skinned) override;

	/** Uploads changed parameters and binds them at UBO_BINDING_CUSTOM_MATERIAL. */
	BIRD_NO_EXPORT void bindCustomResources() override;

   private:
	static uint32_t requireIndex(uint32_t index, uint32_t count, const char* what);

	std::string m_fragmentShaderPath;
	std::string m_vertexShaderPath;
	CustomMaterialUBOData m_parameters{};
	bool m_parametersDirty = true;
	std::shared_ptr<Shader> m_rigidProgram;
	std::shared_ptr<Shader> m_skinnedProgram;
	std::unique_ptr<Buffer<CustomMaterialUBOData>> m_parameterBuffer;
};

}  // namespace bird

#endif	// BIRD_SHADERMATERIAL_H
