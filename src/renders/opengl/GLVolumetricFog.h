#ifndef BIRD_GL_VOLUMETRIC_FOG_H
#define BIRD_GL_VOLUMETRIC_FOG_H

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "../../util/Math.h"
#include "../generic/Fog.h"
#include "GLRenderState.h"
#include "GLShader.h"

namespace bird {
class ResourceManager;
}

namespace bird::gl {

/**
 * Fills a grid of cells in front of the camera with the light that fog
 * scatters and absorbs, for include/fog.glsl to sample at any depth.
 *
 * Fragment shaders write the slices of 3D textures, several per draw, so
 * OpenGL 4.1, OpenGL ES 3.0 and WebGL 2 all qualify. Each frame samples
 * different depths inside the cells, and the previous frame's grid, moved to
 * where the camera looks now, averages them.
 */
class GLVolumetricFog {
   public:
	explicit GLVolumetricFog(ResourceManager& resources);
	~GLVolumetricFog();
	GLVolumetricFog(const GLVolumetricFog&) = delete;
	GLVolumetricFog& operator=(const GLVolumetricFog&) = delete;

	/**
	 * Allocates the grid, or keeps the present one when the size is unchanged.
	 * @throws std::runtime_error when the context cannot render to it.
	 */
	void resize(const fog::GridSize& size);

	/**
	 * Fills the grid. The fog, light, shadow and global blocks must be bound.
	 * Changes the framebuffer and viewport.
	 * @param viewProjection This frame's, for coordinates relative to origin.
	 * @param origin The render origin.
	 * @param distance Depth the grid reaches, in meters.
	 */
	void fill(const Matrix4& viewProjection, const WorldVector3& origin, float distance,
			GLRenderState& state);

	/** Forgets the previous frame, as after a cut to another view. */
	void discardHistory() {
		m_hasHistory = false;
	}

	/** Binds the grid, or an empty one while none is allocated. */
	void bindForSampling() const;

	static constexpr uint32_t kSlicesPerScatter = 4;
	static constexpr uint32_t kSlicesPerIntegrate = 3;

   private:
	void release();
	uint32_t createGrid() const;

	std::shared_ptr<Shader> m_scatterShader;
	std::shared_ptr<Shader> m_integrateShader;
	fog::GridSize m_size{0, 0, 0};
	/** This frame's and the previous frame's scattering, alternating. */
	std::array<uint32_t, 2> m_scattering{0, 0};
	uint32_t m_integrated = 0;
	uint32_t m_empty = 0;
	/** Running sums handed from one integration draw to the next. */
	std::array<uint32_t, 2> m_carry{0, 0};
	std::array<std::vector<uint32_t>, 2> m_scatterTargets;
	std::vector<uint32_t> m_integrateTargets;
	uint32_t m_current = 0;
	uint32_t m_frame = 0;
	bool m_hasHistory = false;
	Matrix4 m_previousViewProjection{1.0f};
	WorldVector3 m_previousOrigin{0.0};
	float m_previousDistance = 0.0f;
};

}  // namespace bird::gl

#endif	// BIRD_GL_VOLUMETRIC_FOG_H
