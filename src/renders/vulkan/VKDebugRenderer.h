#ifndef BIRD_VK_DEBUG_RENDERER_H
#define BIRD_VK_DEBUG_RENDERER_H

#include <memory>
#include <unordered_map>

#include "VKCommands.h"
#include "VKMemory.h"

namespace bird {
class DebugDrawList;
}

namespace bird::vk {

/**
 * Draws a DebugDrawList as lines. Layers the list caches stay on the GPU
 * until they change. The caller binds the debug_line program and the global
 * block.
 */
class VKDebugRenderer {
   public:
	void draw(VKCommands& commands, VKFrameMemory& memory, const DebugDrawList& list);

   private:
	struct Layer {
		std::unique_ptr<VKStorage> vertices;
		uint64_t version = 0;
	};
	std::unordered_map<const void*, Layer> m_layers;
};

}  // namespace bird::vk

#endif	// BIRD_VK_DEBUG_RENDERER_H
