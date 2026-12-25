#include "HostBackend.h"

#include "HostMesh.h"
#include "HostRawBuffer.h"
#include "HostTexture.h"

namespace bird {

const char* HostBackend::name() const {
	return "headless";
}

std::unique_ptr<RawBuffer> HostBackend::createBuffer(
		BufferMode mode, void* data, size_t count, uint16_t elementSize) {
	return std::make_unique<HostRawBuffer>(mode, data, count, elementSize);
}

std::shared_ptr<Texture> HostBackend::createTexture(TextureDescription description) {
	return std::make_shared<HostTexture>(
			description.width, description.height, description.format);
}

std::shared_ptr<Mesh> HostBackend::createMesh(MeshStreams streams) {
	return std::make_shared<HostMesh>(std::move(streams.indices), std::move(streams.positions),
			std::move(streams.normals), std::move(streams.textureCoords),
			std::move(streams.tangents));
}

}  // namespace bird
