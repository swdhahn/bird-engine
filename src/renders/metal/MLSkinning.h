#ifndef BIRD_ML_SKINNING_H
#define BIRD_ML_SKINNING_H

#include <memory>
#include <vector>

#include "../generic/Buffer.h"
#include "../generic/GpuLayouts.h"
#include "../generic/RenderQueue.h"
#include "MLShader.h"

namespace bird::metal {

/**
 * The skinning uniform block (binding 4), shared by every pass.
 *
 * Uploads a palette only when it differs from the last one uploaded this
 * frame, so the meshes of one character upload once per pass at most.
 */
class MLSkinningBlock {
   public:
	MLSkinningBlock();

	/** Forgets the uploaded palette: its contents change every frame. */
	void beginFrame() { m_uploaded = nullptr; }

	/**
	 * Makes a palette current on binding 4.
	 * @throws std::invalid_argument when the palette is empty or exceeds
	 *         MAX_SKINNING_JOINTS entries.
	 */
	void upload(const std::vector<Matrix3x4>& palette);

   private:
	std::unique_ptr<Buffer<Matrix3x4>> m_block;
	const std::vector<Matrix3x4>* m_uploaded = nullptr;
};

/** Whether a material's own surface program may replace the pass's. */
enum class SurfaceOverride : uint8_t {
	Ignore,	 // depth-only passes: the pass program always draws
	Allow	 // color passes: ShaderMaterial programs replace it
};

/**
 * A pass's rigid and skinned programs: the same fragment stage behind two
 * vertex stages.
 */
class MLMeshPrograms {
   public:
	/** @throws std::invalid_argument when either program is null. */
	MLMeshPrograms(std::shared_ptr<Shader> rigid, std::shared_ptr<Shader> skinned,
			MLSkinningBlock& skinning, SurfaceOverride surfaceOverride = SurfaceOverride::Ignore);

	/** Makes the item's palette current; @return the program it needs. */
	MLShader& prepare(const RenderItem& item);
	/**
	 * Whether an item's fragments may be discarded: those of masked
	 * materials, and those of custom surfaces, which decide for themselves.
	 */
	bool mayDiscard(const RenderItem& item) const;

   private:
	std::shared_ptr<Shader> m_rigid;
	std::shared_ptr<Shader> m_skinned;
	MLSkinningBlock& m_skinning;
	SurfaceOverride m_surfaceOverride;
};

}  // namespace bird::metal

#endif	// BIRD_ML_SKINNING_H
