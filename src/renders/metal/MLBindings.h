#ifndef BIRD_ML_BINDINGS_H
#define BIRD_ML_BINDINGS_H

#include <array>
#include <cstdint>

#include "MLApi.h"
#include "MLSlots.h"

namespace bird::metal {

class MLBuffer;

/** Shape a shader expects of a texture; each slot holds one of every kind. */
enum class MLTextureKind : uint8_t { Flat, Cube, Volume, Count };

struct MLTextureBinding {
	id<MTLTexture> texture = nil;
	id<MTLSamplerState> sampler = nil;
};

/**
 * What is bound to each slot, independent of any encoder: the engine binds
 * blocks and textures before the pass that uses them exists. MLRenderEncoder
 * reads the slots a program uses when it draws.
 *
 * Bindings persist until replaced, as in OpenGL, and a uniform buffer
 * updated after it was bound is drawn with its new contents.
 */
class MLBindingTable {
   public:
	/** @param buffer Uniform buffer, or nullptr to clear the slot. */
	void setUniforms(uint32_t slot, MLBuffer* buffer);
	/** Clears every slot that holds the buffer, which is being destroyed. */
	void forget(const MLBuffer* buffer);
	void setTexture(uint32_t slot, MLTextureKind kind, const MLTextureBinding& binding);

	MLBuffer* uniforms(uint32_t slot) const { return m_uniforms[slot]; }
	const MLTextureBinding& texture(uint32_t slot, MLTextureKind kind) const {
		return m_textures[slot][static_cast<size_t>(kind)];
	}

   private:
	std::array<MLBuffer*, slots::kUniformBlocks> m_uniforms{};
	std::array<std::array<MLTextureBinding, static_cast<size_t>(MLTextureKind::Count)>,
			slots::kTextures>
			m_textures;
};

}  // namespace bird::metal

#endif	// BIRD_ML_BINDINGS_H
