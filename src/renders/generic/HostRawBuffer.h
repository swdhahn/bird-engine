#ifndef BIRD_HOSTRAWBUFFER_H
#define BIRD_HOSTRAWBUFFER_H

#include "RawBuffer.h"

namespace bird {

/**
 * Buffer storage for GRAPHICS_PIPELINE_NONE: data stays on the CPU and
 * every GPU operation is a no-op. Lets meshes exist without a graphics
 * context (unit tests, tools, dedicated servers) while navigation baking
 * and physics still read their vertices.
 */
class HostRawBuffer final : public RawBuffer {
   public:
	using RawBuffer::RawBuffer;
	void initialize() override {}
	void initialize(void* /*pData*/, size_t size) override { m_size = size; }
	void update(void* /*pData*/, size_t /*size*/,
				uint32_t /*offset*/) override {}
	void bindToBindingPoint() override {}
};

}  // namespace bird

#endif	// BIRD_HOSTRAWBUFFER_H
