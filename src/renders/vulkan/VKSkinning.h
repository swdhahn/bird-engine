#ifndef BIRD_VK_SKINNING_H
#define BIRD_VK_SKINNING_H

#include <memory>
#include <unordered_map>
#include <vector>

#include "../generic/RenderQueue.h"
#include "../generic/Shader.h"
#include "VKCommands.h"

namespace bird::vk {

/**
 * Joint palettes in frame memory (binding 4). Each is copied once per frame,
 * however many meshes, passes and views draw with it.
 */
class VKSkinningBlock {
   public:
	/** Forgets the copies: palettes change every frame. */
	void beginFrame() {
		m_copies.clear();
	}
	/**
	 * Binds a palette.
	 * @throws std::invalid_argument when the palette is empty or exceeds
	 *         MAX_SKINNING_JOINTS entries.
	 */
	void bind(VKCommands& commands, const std::vector<Matrix3x4>& palette);

   private:
	std::unordered_map<const std::vector<Matrix3x4>*, VKSlice> m_copies;
};

/**
 * A pass's rigid, instanced and skinned programs: the same fragment stage
 * behind three vertex stages. prepare() binds whichever program an item needs, only
 * when it changes, and the item's palette.
 */
class VKMeshPrograms {
   public:
	/** Whether a material's own surface program may replace the pass's. */
	enum class SurfaceOverride : uint8_t {
		Ignore,	 // depth-only passes: the pass program always draws
		Allow	 // color passes: ShaderMaterial programs replace it
	};

	/** @throws std::invalid_argument when a program is null. */
	VKMeshPrograms(std::shared_ptr<Shader> rigid, std::shared_ptr<Shader> instanced,
			std::shared_ptr<Shader> skinned,
			VKSkinningBlock& skinning, SurfaceOverride surfaceOverride = SurfaceOverride::Ignore);

	/** Call when something else may have bound a program. */
	void reset() {
		m_bound = nullptr;
	}
	/** Whether prepareInstanced() can draw an item: it is rigid, with the pass's program. */
	bool canInstance(const RenderItem& item) const {
		return !item.isSkinned() && customProgram(item) == nullptr;
	}
	/** Binds the program that reads transforms per instance. @return The program. */
	const VKShader& prepareInstanced(VKCommands& commands);
	/** Binds the item's program and palette. @return The program. */
	const VKShader& prepare(VKCommands& commands, const RenderItem& item);

   private:
	/** The program of the item's material, or nullptr. */
	const Shader* customProgram(const RenderItem& item) const;
	void bind(VKCommands& commands, const VKShader& program);

	std::shared_ptr<Shader> m_rigid;
	std::shared_ptr<Shader> m_instanced;
	std::shared_ptr<Shader> m_skinned;
	VKSkinningBlock& m_skinning;
	SurfaceOverride m_surfaceOverride;
	const VKShader* m_bound = nullptr;
};

}  // namespace bird::vk

#endif	// BIRD_VK_SKINNING_H
