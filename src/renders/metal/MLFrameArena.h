#ifndef BIRD_ML_FRAME_ARENA_H
#define BIRD_ML_FRAME_ARENA_H

#include <cstddef>
#include <vector>

#include "MLApi.h"

namespace bird::metal {

/**
 * Part of a Metal buffer. Does not keep the buffer alive: the arena, the
 * owning resource or the command buffer that uses it does.
 */
struct MLSlice {
	__unsafe_unretained id<MTLBuffer> buffer = nil;
	size_t offset = 0;

	/** CPU address of the slice; the buffer must be shared storage. */
	void* contents() const { return static_cast<uint8_t*>(buffer.contents) + offset; }
	/** The slice starting `bytes` further on. */
	MLSlice at(size_t bytes) const { return {buffer, offset + bytes}; }
	bool operator==(const MLSlice& other) const {
		return buffer == other.buffer && offset == other.offset;
	}
	bool operator!=(const MLSlice& other) const { return !(*this == other); }
};

/**
 * Bump allocator for data that lives for one frame: uniform blocks, particle
 * and UI vertices, debug lines. A frame that needs more than one block gets
 * further blocks, which later frames reuse.
 */
class MLFrameArena {
   public:
	/** Offset alignment that every buffer binding accepts. */
	static constexpr size_t kAlignment = 256;
	static constexpr size_t kBlockBytes = 4 * 1024 * 1024;

	explicit MLFrameArena(id<MTLDevice> device) : m_device(device) {}

	/** Reserves uninitialized memory. O(1) unless a block must be created. */
	MLSlice allocate(size_t bytes);
	/** Copies data into fresh memory. */
	MLSlice upload(const void* data, size_t bytes);

	/**
	 * Recycles everything. Call once the GPU has finished the frame. Blocks
	 * the frame did not touch are released.
	 */
	void reset();

	/** Bytes handed out since the last reset, padding included. */
	size_t usedBytes() const;
	size_t blockCount() const { return m_blocks.size(); }

   private:
	id<MTLDevice> m_device;
	std::vector<id<MTLBuffer>> m_blocks;
	/** Block being filled, and how far. */
	size_t m_block = 0;
	size_t m_used = 0;
	/** Bytes used in the blocks before m_block. */
	size_t m_usedBefore = 0;
};

}  // namespace bird::metal

#endif	// BIRD_ML_FRAME_ARENA_H
