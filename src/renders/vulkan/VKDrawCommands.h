#ifndef BIRD_VK_DRAW_COMMANDS_H
#define BIRD_VK_DRAW_COMMANDS_H

#include <vector>

#include "../generic/DrawBatches.h"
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

/** Copies the transforms of batched items, in their order, for drawInstances(). */
VKSlice uploadTransforms(const std::vector<RenderItem>& items, const DrawBatches& batches);

/**
 * Draws one mesh for a batch, with an instanced program bound last.
 * @param transforms From uploadTransforms() of the same batches.
 */
void drawInstances(VKCommands& commands, const VKShader& program, const Mesh& mesh,
		const VKSlice& transforms, const DrawBatch& batch);

/**
 * Draws opaque render items. Those that share mesh and material become one
 * instanced draw, unless they are skinned or have a program of their own.
 * @param state State of the pass; each material sets the culling.
 */
void drawItems(VKCommands& commands, const std::vector<RenderItem>& items,
		VKMeshPrograms& programs, VKRenderState state);

/** Covers the targets with a program that uses passthrough.vert. */
void drawFullscreenQuad(VKCommands& commands, const VKShader& program);

}  // namespace bird::vk

#endif	// BIRD_VK_DRAW_COMMANDS_H
