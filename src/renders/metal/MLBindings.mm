#include "MLBindings.h"

namespace bird::metal {

void MLBindingTable::setUniforms(uint32_t slot, MLBuffer* buffer) {
	m_uniforms.at(slot) = buffer;
}

void MLBindingTable::forget(const MLBuffer* buffer) {
	for (MLBuffer*& bound : m_uniforms) {
		if (bound == buffer) bound = nullptr;
	}
}

void MLBindingTable::setTexture(
		uint32_t slot, MLTextureKind kind, const MLTextureBinding& binding) {
	m_textures.at(slot).at(static_cast<size_t>(kind)) = binding;
}

}  // namespace bird::metal
