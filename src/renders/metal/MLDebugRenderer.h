#ifndef BIRD_ML_DEBUG_RENDERER_H
#define BIRD_ML_DEBUG_RENDERER_H

#include <memory>
#include <unordered_map>

#include "MLBuffer.h"
#include "MLRenderEncoder.h"

namespace bird {
class DebugDrawList;
class ResourceManager;
}  // namespace bird

namespace bird::metal {

/**
 * Draws a DebugDrawList as lines: transient ones from the frame arena, and
 * each cached layer from its own buffer, uploaded again only when the
 * layer's version changes.
 */
class MLDebugRenderer {
   public:
	explicit MLDebugRenderer(ResourceManager& resources);

	/** @param encoder The HDR pass. */
	void draw(const DebugDrawList& list, MLRenderEncoder& encoder);

   private:
	struct Layer {
		std::unique_ptr<MLBuffer> vertices;
		uint64_t version = 0;
	};

	std::shared_ptr<Shader> m_shader;
	std::unordered_map<const void*, Layer> m_layers;
};

}  // namespace bird::metal

#endif	// BIRD_ML_DEBUG_RENDERER_H
