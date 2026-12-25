#include "MLFrameArena.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace bird::metal {

MLSlice MLFrameArena::allocate(size_t bytes) {
	const size_t size = (std::max<size_t>(bytes, 1) + kAlignment - 1) / kAlignment * kAlignment;
	while (m_block < m_blocks.size() && m_used + size > m_blocks[m_block].length) {
		m_usedBefore += m_used;
		m_used = 0;
		m_block++;
	}
	if (m_block == m_blocks.size()) {
		id<MTLBuffer> block = [m_device newBufferWithLength:std::max(size, kBlockBytes)
													options:MTLResourceStorageModeShared];
		if (block == nil) throw std::runtime_error("MLFrameArena: out of memory");
		block.label = @"Frame arena";
		m_blocks.push_back(block);
	}
	const MLSlice slice{m_blocks[m_block], m_used};
	m_used += size;
	return slice;
}

MLSlice MLFrameArena::upload(const void* data, size_t bytes) {
	const MLSlice slice = allocate(bytes);
	std::memcpy(slice.contents(), data, bytes);
	return slice;
}

void MLFrameArena::reset() {
	m_blocks.resize(std::min(m_block + 1, m_blocks.size()));
	m_block = 0;
	m_used = 0;
	m_usedBefore = 0;
}

size_t MLFrameArena::usedBytes() const {
	return m_usedBefore + m_used;
}

}  // namespace bird::metal
