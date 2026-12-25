#include "VKSkinning.h"

#include <stdexcept>

#include "../generic/GpuLayouts.h"
#include "../generic/Material.h"
#include "VKContext.h"

namespace bird::vk {

void VKSkinningBlock::bind(VKCommands& commands, const std::vector<Matrix3x4>& palette) {
	if (palette.empty() || palette.size() > MAX_SKINNING_JOINTS) {
		throw std::invalid_argument("VKSkinningBlock::bind: palette must hold 1.." +
									std::to_string(MAX_SKINNING_JOINTS) + " joints");
	}
	const auto [copy, added] = m_copies.try_emplace(&palette);
	if (added) {
		copy->second = VKContext::current().frames().memory().uniform(
				palette.data(), palette.size() * sizeof(Matrix3x4));
	}
	commands.bindBlock(UBO_BINDING_SKINNING, copy->second);
}

VKMeshPrograms::VKMeshPrograms(std::shared_ptr<Shader> rigid, std::shared_ptr<Shader> instanced,
		std::shared_ptr<Shader> skinned, VKSkinningBlock& skinning,
		SurfaceOverride surfaceOverride)
	: m_rigid(std::move(rigid)),
	  m_instanced(std::move(instanced)),
	  m_skinned(std::move(skinned)),
	  m_skinning(skinning),
	  m_surfaceOverride(surfaceOverride) {
	if (!m_rigid || !m_instanced || !m_skinned) {
		throw std::invalid_argument("VKMeshPrograms: all three programs required");
	}
}

const Shader* VKMeshPrograms::customProgram(const RenderItem& item) const {
	if (m_surfaceOverride == SurfaceOverride::Ignore || item.material == nullptr) return nullptr;
	return item.material->getSurfaceProgram(item.isSkinned());
}

void VKMeshPrograms::bind(VKCommands& commands, const VKShader& program) {
	if (&program == m_bound) return;
	commands.bindProgram(program);
	m_bound = &program;
}

const VKShader& VKMeshPrograms::prepareInstanced(VKCommands& commands) {
	const auto& program = static_cast<const VKShader&>(*m_instanced);
	bind(commands, program);
	return program;
}

const VKShader& VKMeshPrograms::prepare(VKCommands& commands, const RenderItem& item) {
	const Shader* program = customProgram(item);
	if (!program) program = item.isSkinned() ? m_skinned.get() : m_rigid.get();
	const auto& shader = static_cast<const VKShader&>(*program);
	bind(commands, shader);
	if (item.isSkinned()) m_skinning.bind(commands, *item.skinPalette);
	return shader;
}

}  // namespace bird::vk
