#ifndef BIRD_ML_RENDER_TARGETS_H
#define BIRD_ML_RENDER_TARGETS_H

#include <cstdint>
#include <memory>

#include "MLTexture.h"

namespace bird::metal {

/**
 * Render targets for one frame: the window's size times the render scale.
 *
 *   G-buffer  albedo+AO (sRGB8A8), normal+roughness+metallic (RGBA16F), HDR
 *             accumulation (RGBA16F) and depth
 *   HDR       the same HDR texture with a copy of the depth, so lighting can
 *             test against depth while it samples it
 *   LDR       tone-mapped RGBA8 input to FXAA
 */
class MLRenderTargets {
   public:
	/** @throws std::runtime_error when Metal cannot create a target. */
	MLRenderTargets(uint32_t width, uint32_t height);

	const MLTexture& albedoOcclusion() const { return *m_albedoOcclusion; }
	const MLTexture& normalRoughnessMetallic() const { return *m_normalRoughnessMetallic; }
	const MLTexture& hdrColor() const { return *m_hdrColor; }
	/** Depth of the G-buffer, for sampling. */
	const MLTexture& depth() const { return *m_depth; }
	/** Copy of depth() that the HDR pass tests against. */
	const MLTexture& hdrDepth() const { return *m_hdrDepth; }
	const MLTexture& ldrColor() const { return *m_ldrColor; }

	uint32_t width() const { return m_width; }
	uint32_t height() const { return m_height; }

	/** Records the copy of depth() to hdrDepth(). */
	void copyDepth();
	/** Binds the G-buffer for sampling. */
	void bindGBuffer() const;

   private:
	uint32_t m_width;
	uint32_t m_height;
	std::shared_ptr<MLTexture> m_albedoOcclusion;
	std::shared_ptr<MLTexture> m_normalRoughnessMetallic;
	std::shared_ptr<MLTexture> m_hdrColor;
	std::shared_ptr<MLTexture> m_depth;
	std::shared_ptr<MLTexture> m_hdrDepth;
	std::shared_ptr<MLTexture> m_ldrColor;
};

}  // namespace bird::metal

#endif	// BIRD_ML_RENDER_TARGETS_H
