#include "VKTexture.h"

#include <cmath>
#include <stdexcept>

#include "../generic/PixelFormats.h"
#include "VKContext.h"

namespace bird::vk {

namespace {

VkFormat formatOf(uint32_t format) {
	if (isDepthFormat(format)) return VK_FORMAT_D32_SFLOAT;
	if (format & FORMAT_RGBA16F) return VK_FORMAT_R16G16B16A16_SFLOAT;
	if (format & FORMAT_RG16F) return VK_FORMAT_R16G16_SFLOAT;
	if (eightBitChannels(format) == 0) {
		throw std::invalid_argument("VKTexture: no storage format specified.");
	}
	// Smaller layouts become RGBA: many GPUs have no 3-channel images.
	return (format & FORMAT_SRGB) ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
}

uint32_t fullMipChain(uint32_t width, uint32_t height) {
	uint32_t levels = 1;
	for (uint32_t size = std::max(width, height); size > 1; size /= 2) levels++;
	return levels;
}

std::unique_ptr<VKImage> createImage(const TextureDescription& description) {
	const uint32_t format = description.format;
	const bool depth = isDepthFormat(format);
	VKImageDescription image;
	image.format = formatOf(format);
	image.extent = {description.width, description.height, 1};
	image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
				  VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	// Any texture without contents may become a render target.
	if (depth) {
		image.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	} else if (!description.pixels) {
		image.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	}
	VKSampling sampling;
	sampling.nearest = description.nearestFiltering;
	sampling.clampToEdge = description.clampToEdge;
	sampling.depthCompare = description.depthCompare;
	sampling.mipmaps = (format & FORMAT_HAS_MIPMAPS) != 0;
	if (sampling.mipmaps) image.levels = fullMipChain(description.width, description.height);
	VKContext& context = VKContext::current();
	image.sampler = context.samplers().get(sampling);
	return std::make_unique<VKImage>(context.device(), image);
}

}  // namespace

VKTexture::VKTexture(TextureDescription description)
	: Texture(nullptr, description.width, description.height, description.format),
	  m_image(createImage(description)) {
	VKUploads& uploads = VKContext::current().uploads();
	if (description.pixels) {
		const size_t pixelCount = static_cast<size_t>(m_width) * m_height;
		const uint32_t channels = eightBitChannels(m_format);
		if (channels == 1 || channels == 2 || channels == 3) {
			const std::vector<uint8_t> rgba =
					expandToRgba(description.pixels.get(), m_width, m_height, channels);
			uploads.fillImage(*m_image, rgba.data(), rgba.size());
		} else {
			const size_t pixelSize = (m_format & FORMAT_RGBA16F) ? 8 : 4;
			uploads.fillImage(*m_image, description.pixels.get(), pixelCount * pixelSize);
		}
	}
	m_pData = description.pixels.release();
}

void VKTexture::swapFrom(Texture& other) {
	auto* texture = dynamic_cast<VKTexture*>(&other);
	if (texture == nullptr) {
		throw std::invalid_argument("VKTexture::swapFrom: not a Vulkan texture");
	}
	Texture::swapFrom(other);
	std::swap(m_image, texture->m_image);
}

void VKTexture::updateRegion(
		uint32_t x, uint32_t y, uint32_t width, uint32_t height, const uint8_t* pixels) {
	storeRegion(x, y, width, height, pixels);
	VKContext::current().uploads().updateImage(*m_image, pixels,
			static_cast<VkDeviceSize>(width) * height * 4,
			{static_cast<int32_t>(x), static_cast<int32_t>(y)}, {width, height});
}

VKSampledImage sampledImage(const Texture& texture) {
	return static_cast<const VKTexture&>(texture).image().sampled();
}

}  // namespace bird::vk
