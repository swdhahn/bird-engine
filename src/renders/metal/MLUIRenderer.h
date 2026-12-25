#ifndef BIRD_ML_UI_RENDERER_H
#define BIRD_ML_UI_RENDERER_H

#include <memory>

#include "MLRenderEncoder.h"

namespace bird {
class ResourceManager;
class UIDrawList;
}  // namespace bird

namespace bird::metal {

/** Draws a UIDrawList from the frame arena, one draw per texture change. */
class MLUIRenderer {
   public:
	explicit MLUIRenderer(ResourceManager& resources);

	/**
	 * Blends every command over the encoder's target; commands without a
	 * texture use the font atlas. The global block must hold the projection.
	 */
	void draw(const UIDrawList& list, const Texture* atlas, MLRenderEncoder& encoder);

   private:
	std::shared_ptr<Shader> m_shader;
};

}  // namespace bird::metal

#endif	// BIRD_ML_UI_RENDERER_H
