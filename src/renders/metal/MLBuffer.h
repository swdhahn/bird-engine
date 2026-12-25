#ifndef BIRD_ML_BUFFER_H
#define BIRD_ML_BUFFER_H

#include <cstdint>
#include <vector>

#include "../generic/RawBuffer.h"
#include "MLFrameArena.h"

namespace bird::metal {

/**
 * Metal vertex, index or uniform buffer.
 *
 * Draws are encoded now but run later, so contents the GPU may still read
 * are never overwritten:
 * - uniform buffers keep a CPU copy, and every change is drawn from a fresh
 *   slice of the frame arena;
 * - vertex and index buffers move to a new allocation when the old one may
 *   still be in use.
 */
class MLBuffer : public RawBuffer {
   public:
	/** @throws std::invalid_argument without a target or BUFFER_STAGED. */
	MLBuffer(BufferMode mode, void* data, size_t size, uint16_t dataSize);
	~MLBuffer() override;
	MLBuffer(const MLBuffer&) = delete;
	MLBuffer& operator=(const MLBuffer&) = delete;

	void initialize() override;
	void initialize(void* data, size_t size) override;
	/**
	 * Grows geometrically when the write starts at 0.
	 * @throws std::out_of_range when an offset write exceeds the capacity.
	 */
	void update(void* data, size_t size, uint32_t offset) override;
	void bindToBindingPoint() override;

	/** Current contents, for commands recorded from now on. */
	MLSlice slice();
	/** True after initialize() has allocated storage. */
	bool hasStorage() const { return m_storageAllocated; }

   private:
	bool isUniform() const { return (m_bufferMode & BUFFER_UNIFORM) != 0; }
	size_t byteSize() const { return m_size * m_dataSize; }
	/** Replaces the storage. @param data Contents, or nullptr for zeros. */
	void allocate(const void* data);

	bool m_storageAllocated = false;
	/** Vertex and index contents, and the submission that last used them. */
	id<MTLBuffer> m_buffer = nil;
	uint64_t m_lastUse = 0;
	/** Uniform contents, and their copy in the arena of frame m_sliceFrame. */
	std::vector<uint8_t> m_uniforms;
	MLSlice m_slice;
	uint64_t m_sliceFrame = 0;
};

}  // namespace bird::metal

#endif	// BIRD_ML_BUFFER_H
