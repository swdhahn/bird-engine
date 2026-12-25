#include "MLSkinning.h"

#include <stdexcept>
#include <string>

#include "../../animation/skeletal/Skeleton.h"
#include "../generic/Material.h"

namespace bird::metal {

static_assert(Skeleton::kMaxJoints == MAX_SKINNING_JOINTS,
		"skeleton joint limit must match the skinning block");

MLSkinningBlock::MLSkinningBlock() {
	auto identity = std::make_unique<Matrix3x4[]>(MAX_SKINNING_JOINTS);
	for (uint32_t i = 0; i < MAX_SKINNING_JOINTS; ++i) {
		identity[i] = Matrix3x4(Vector4(1, 0, 0, 0), Vector4(0, 1, 0, 0), Vector4(0, 0, 1, 0));
	}
	m_block = BufferBuilder<Matrix3x4>(BUFFER_UNIFORM | BUFFER_STAGED | BUFFER_DYNAMIC)
					  .data(std::move(identity), MAX_SKINNING_JOINTS)
					  .bindingPoint(UBO_BINDING_SKINNING)
					  .build();
}

void MLSkinningBlock::upload(const std::vector<Matrix3x4>& palette) {
	if (palette.empty() || palette.size() > MAX_SKINNING_JOINTS) {
		throw std::invalid_argument("MLSkinningBlock::upload: palette must hold 1.." +
									std::to_string(MAX_SKINNING_JOINTS) + " joints");
	}
	if (&palette != m_uploaded) {
		// Joints past the palette keep stale data; vertices never index them
		// because skin streams are validated against the skeleton.
		m_block->update(const_cast<Matrix3x4*>(palette.data()), palette.size(), 0);
		m_uploaded = &palette;
	}
	m_block->bindToBindingPoint();
}

MLMeshPrograms::MLMeshPrograms(std::shared_ptr<Shader> rigid, std::shared_ptr<Shader> skinned,
		MLSkinningBlock& skinning, SurfaceOverride surfaceOverride)
	: m_rigid(std::move(rigid)),
	  m_skinned(std::move(skinned)),
	  m_skinning(skinning),
	  m_surfaceOverride(surfaceOverride) {
	if (!m_rigid || !m_skinned) {
		throw std::invalid_argument("MLMeshPrograms: both programs required");
	}
}

MLShader& MLMeshPrograms::prepare(const RenderItem& item) {
	Shader* custom = nullptr;
	if (m_surfaceOverride == SurfaceOverride::Allow && item.material != nullptr) {
		custom = item.material->getSurfaceProgram(item.isSkinned());
	}
	if (item.isSkinned()) m_skinning.upload(*item.skinPalette);
	if (custom != nullptr) return native(*custom);
	return native(item.isSkinned() ? *m_skinned : *m_rigid);
}

bool MLMeshPrograms::mayDiscard(const RenderItem& item) const {
	const Material* material = item.material;
	if (material == nullptr) return false;
	return material->getBlendMode() == BlendMode::Masked ||
		   (m_surfaceOverride == SurfaceOverride::Allow &&
				   item.material->getSurfaceProgram(item.isSkinned()) != nullptr);
}

}  // namespace bird::metal
