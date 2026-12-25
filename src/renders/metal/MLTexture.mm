#include "MLTexture.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <vector>

#include "../generic/PixelFormats.h"
#include "MLContext.h"
#include "MLFormats.h"

namespace bird::metal {

namespace {

id<MTLTexture> createStorage(const TextureDescription& source, const MLPixelLayout& layout,
		bool mipmapped) {
	MTLTextureDescriptor* description =
			[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:layout.format
															   width:source.width
															  height:source.height
														   mipmapped:mipmapped];
	description.storageMode = MTLStorageModePrivate;
	description.usage = MTLTextureUsageShaderRead;
	// Pixels supplied up front mean an image, their absence a render target.
	if (source.pixels == nullptr) description.usage |= MTLTextureUsageRenderTarget;
	if (layout.swizzled) description.usage |= MTLTextureUsagePixelFormatView;
	id<MTLTexture> texture = [MLContext::current().device() newTextureWithDescriptor:description];
	if (texture == nil) throw std::runtime_error("MLTexture: Metal could not create the texture");
	return texture;
}

}  // namespace

void uploadPixels(id<MTLTexture> texture, uint32_t slice, const void* pixels,
		uint32_t bytesPerPixel, const MTLRegion& region) {
	MLContext& context = MLContext::current();
	const size_t rowBytes = region.size.width * bytesPerPixel;
	const size_t bytes = rowBytes * region.size.height;
	id<MTLBuffer> staged = context.stage(pixels, bytes);
	[context.uploads() copyFromBuffer:staged
						 sourceOffset:0
					sourceBytesPerRow:rowBytes
				  sourceBytesPerImage:bytes
						   sourceSize:region.size
							toTexture:texture
					 destinationSlice:slice
					 destinationLevel:0
					destinationOrigin:region.origin];
}

std::shared_ptr<MLTexture> MLTexture::create(TextureDescription description) {
	const bool depth = isDepthFormat(description.format);
	const bool mipmapped = (description.format & FORMAT_HAS_MIPMAPS) != 0 &&
						   std::max(description.width, description.height) > 1;
	@autoreleasepool {
		MLContext& context = MLContext::current();
		const MLPixelLayout layout = pixelLayout(description.format);
		id<MTLTexture> storage = createStorage(description, layout, mipmapped);
		if (description.pixels) {
			std::vector<uint8_t> expanded;
			const uint8_t* source = description.pixels.get();
			if (layout.expandFrom != 0) {
				expanded = expandToRgba(source, description.width, description.height, layout.expandFrom);
				source = expanded.data();
			}
			uploadPixels(storage, 0, source, layout.bytesPerPixel,
					MTLRegionMake2D(0, 0, description.width, description.height));
			if (mipmapped) [context.uploads() generateMipmapsForTexture:storage];
		}

		MLTextureBinding binding;
		binding.texture = layout.swizzled
								  ? [storage newTextureViewWithPixelFormat:layout.format
															   textureType:MTLTextureType2D
																	levels:NSMakeRange(0,
																				   storage.mipmapLevelCount)
																	slices:NSMakeRange(0, 1)
																   swizzle:layout.swizzle]
								  : storage;
		binding.sampler = context.sampler({!description.nearestFiltering, mipmapped,
				description.clampToEdge || depth, description.depthCompare});
		return std::make_shared<MLTexture>(description.pixels.release(), description.width,
				description.height, description.format, storage, binding);
	}
}

MLTexture::MLTexture(uint8_t* data, uint32_t width, uint32_t height, TextureFormat format,
		id<MTLTexture> storage, const MLTextureBinding& binding)
	: Texture(data, width, height, format), m_storage(storage), m_binding(binding) {}

void MLTexture::swapFrom(Texture& other) {
	Texture::swapFrom(other);
	auto* metal = dynamic_cast<MLTexture*>(&other);
	if (metal == nullptr) return;
	std::swap(m_storage, metal->m_storage);
	std::swap(m_binding, metal->m_binding);
}

void MLTexture::updateRegion(
		uint32_t x, uint32_t y, uint32_t width, uint32_t height, const uint8_t* pixels) {
	if ((m_format & FORMAT_HAS_MIPMAPS) != 0) {
		throw std::logic_error("MLTexture::updateRegion: a mipmapped texture needs a full rebuild");
	}
	if ((m_format & ~FORMAT_SRGB) != FORMAT_8RGBA) {
		throw std::invalid_argument("MLTexture::updateRegion: only FORMAT_8RGBA is supported");
	}
	if (pixels == nullptr || width == 0 || height == 0 || x > m_width || y > m_height ||
			width > m_width - x || height > m_height - y) {
		throw std::invalid_argument("MLTexture::updateRegion: region is outside the texture");
	}
	if (m_pData == nullptr) {
		throw std::logic_error("MLTexture::updateRegion: texture has no CPU pixel buffer");
	}
	@autoreleasepool {
		uploadPixels(m_storage, 0, pixels, 4, MTLRegionMake2D(x, y, width, height));
	}
	for (uint32_t row = 0; row < height; row++) {
		std::memcpy(m_pData + (static_cast<size_t>(y + row) * m_width + x) * 4,
				pixels + static_cast<size_t>(row) * width * 4, static_cast<size_t>(width) * 4);
	}
}

}  // namespace bird::metal
