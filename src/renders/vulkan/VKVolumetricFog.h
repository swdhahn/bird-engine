#ifndef BIRD_VK_VOLUMETRIC_FOG_H
#define BIRD_VK_VOLUMETRIC_FOG_H

#include <array>
#include <memory>

#include "../../util/Math.h"
#include "../generic/Fog.h"
#include "VKCommands.h"

namespace bird::vk {

/**
 * Fills a grid of cells in front of the camera with the light that fog
 * scatters and absorbs, for include/fog.glsl to sample at any depth.
 *
 * Two compute dispatches do it: one lights the cells, blending them with the
 * previous frame's, and one adds each column up from front to back.
 */
class VKVolumetricFog {
   public:
	explicit VKVolumetricFog(VKContext& context);

	/** Allocates the grid, or keeps the present one when the size is unchanged. */
	void resize(const fog::GridSize& size);

	/**
	 * Fills the grid and binds it, outside of rendering. The fog, light,
	 * shadow and global blocks and their textures must be bound.
	 * @param viewProjection This frame's, for coordinates relative to origin.
	 * @param origin The render origin.
	 * @param distance Depth the grid reaches, in meters.
	 */
	void fill(VKCommands& commands, const Matrix4& viewProjection, const WorldVector3& origin,
			float distance);

	/** Forgets the previous frame, as after a cut to another view. */
	void discardHistory() {
		m_hasHistory = false;
	}

   private:
	std::unique_ptr<VKImage> createGrid() const;

	VKContext& m_context;
	VKShader m_scatterShader;
	VKShader m_integrateShader;
	fog::GridSize m_size{0, 0, 0};
	/** This frame's and the previous frame's scattering, alternating. */
	std::array<std::unique_ptr<VKImage>, 2> m_scattering;
	std::unique_ptr<VKImage> m_integrated;
	uint32_t m_current = 0;
	uint32_t m_frame = 0;
	bool m_hasHistory = false;
	Matrix4 m_previousViewProjection{1.0f};
	WorldVector3 m_previousOrigin{0.0};
	float m_previousDistance = 0.0f;
};

}  // namespace bird::vk

#endif	// BIRD_VK_VOLUMETRIC_FOG_H
