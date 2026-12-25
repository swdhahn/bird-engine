//
// Created by Seth Hahn on 11/18/22.
//

#include "RawBuffer.h"

#include "GraphicsBackend.h"

namespace bird {

RawBuffer::RawBuffer(BufferMode mode, size_t size, uint16_t dataSize)
	: RawBuffer(mode, nullptr, size, dataSize) {}
RawBuffer::RawBuffer(BufferMode mode, void* pData, size_t size,
					 uint16_t dataSize)
	: m_pData(pData), m_size(size), m_bufferMode(mode), m_dataSize(dataSize) {}
RawBuffer::~RawBuffer() {}

std::unique_ptr<RawBuffer> createRawBuffer(
		BufferMode mode, void* pData, size_t count, uint16_t dataSize) {
	return activeGraphicsBackend().createBuffer(mode, pData, count, dataSize);
}

}  // namespace bird
