#ifndef BIRD_ML_DRAW_COMMANDS_H
#define BIRD_ML_DRAW_COMMANDS_H

#include <vector>

#include "../generic/Material.h"
#include "../generic/RenderQueue.h"
#include "MLRenderEncoder.h"
#include "MLSkinning.h"

namespace bird::metal {

/**
 * Binds a material's uniform block (binding 1) and its textures to slots
 * 0..4, and applies its face culling.
 */
void bindMaterial(Material& material, MLRenderEncoder& encoder);

/** Draws one item with the program it needs; its material must be bound. */
void drawItem(const RenderItem& item, MLMeshPrograms& programs, MLRenderEncoder& encoder);

/**
 * Draws render items, rebinding a material only when it changes between
 * consecutive items.
 */
void drawItems(const std::vector<RenderItem>& items, MLMeshPrograms& programs,
		MLRenderEncoder& encoder);

}  // namespace bird::metal

#endif	// BIRD_ML_DRAW_COMMANDS_H
