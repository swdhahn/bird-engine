#ifndef BIRD_VK_UI_RENDERER_H
#define BIRD_VK_UI_RENDERER_H

#include "VKCommands.h"
#include "VKMemory.h"

namespace bird {
class Texture;
class UIDrawList;
}  // namespace bird

namespace bird::vk {

/**
 * Draws a UIDrawList from one interleaved vertex buffer in frame memory.
 * The caller binds the UI program and the global block.
 */
class VKUIRenderer {
   public:
	/** Commands without a texture use the font atlas. */
	void draw(VKCommands& commands, VKFrameMemory& memory, const UIDrawList& list,
			const Texture* atlas) const;
};

}  // namespace bird::vk

#endif	// BIRD_VK_UI_RENDERER_H
