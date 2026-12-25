#ifndef BIRD_VK_DRAW_COMMANDS_H
#define BIRD_VK_DRAW_COMMANDS_H

#include <vector>

#include "../generic/Material.h"
#include "../generic/Mesh.h"
#include "../generic/RenderQueue.h"
#include "VKCommands.h"
#include "VKSkinning.h"

namespace bird::vk {

/** Binds a material's uniform block (binding 1) and its textures 0..4. */
void bindMaterial(VKCommands& commands, Material& material);

/** Face culling a material asks for. */
VKCull materialCull(const Material& material);

/** Draws a mesh with the program bound last. */
void drawMesh(VKCommands& commands, const VKShader& program, const Mesh& mesh);

/**
 * Draws render items, binding the rigid or skinned program each needs and
 * rebinding a material only when it changes between consecutive items.
 * @param state State of the pass; each material sets the culling.
 */
void drawItems(VKCommands& commands, const std::vector<RenderItem>& items,
		VKMeshPrograms& programs, VKRenderState state);

/** Covers the targets with a program that uses passthrough.vert. */
void drawFullscreenQuad(VKCommands& commands, const VKShader& program);

}  // namespace bird::vk

#endif	// BIRD_VK_DRAW_COMMANDS_H
