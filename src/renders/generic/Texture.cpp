//
// Created by Seth Hahn on 11/17/22.
//

#include "Texture.h"

#define STB_IMAGE_IMPLEMENTATION
#include "../../util/stb_image.h"
#include <cstring>
#include <stdexcept>
#include <utility>
#include "GraphicsBackend.h"

namespace bird {

TextureBuilder::TextureBuilder(uint8_t* pData, uint32_t width, uint32_t height,
							   TextureFormat format)
	: m_pData(pData), m_width(width), m_height(height), m_format(format) {}

TextureBuilder::TextureBuilder(uint32_t width, uint32_t height,
							   TextureFormat format)
	: TextureBuilder(nullptr, width, height, format) {}

TextureBuilder& TextureBuilder::generateMipMaps() {
	m_generateMipMaps = true;
	return *this;
}

TextureBuilder& TextureBuilder::filterLinear() {
	m_linearFiltering = true;
	return *this;
}

TextureBuilder& TextureBuilder::filterNearest() {
	m_nearestFiltering = true;
	return *this;
}

TextureBuilder& TextureBuilder::srgb() {
	m_srgb = true;
	return *this;
}

TextureBuilder& TextureBuilder::clampToEdge() {
	m_clampToEdge = true;
	return *this;
}

TextureBuilder& TextureBuilder::depthCompare() {
	m_depthCompare = true;
	return *this;
}

std::shared_ptr<Texture> TextureBuilder::build() {
	const bool depth = isDepthFormat(m_format);
	if (m_depthCompare && !depth) {
		throw std::logic_error(
			"TextureBuilder: depthCompare() requires a depth format.");
	}
	uint32_t format = m_format;
	if (m_srgb) format |= FORMAT_SRGB;
	// Mipmaps are meaningless on depth and render-target float formats.
	if (m_generateMipMaps && !depth && !isFloatColorFormat(m_format)) {
		format |= FORMAT_HAS_MIPMAPS;
	}
	TextureDescription description;
	description.pixels.reset(std::exchange(m_pData, nullptr));
	description.width = m_width;
	description.height = m_height;
	description.format = static_cast<TextureFormat>(format);
	description.nearestFiltering = m_nearestFiltering;
	description.clampToEdge = m_clampToEdge || depth;
	description.depthCompare = m_depthCompare;
	return activeGraphicsBackend().createTexture(std::move(description));
}

Texture::Texture(uint8_t* pData, uint32_t width, uint32_t height,
				 TextureFormat format)
	: m_pData(pData), m_width(width), m_height(height), m_format(format) {}

Texture::~Texture() {
	delete[] m_pData;
}

void Texture::read() {}

void Texture::write() {}

const TextureFormat& Texture::getFormat() {
	return m_format;
}
uint32_t Texture::getWidth() {
	return m_width;
}
uint32_t Texture::getHeight() {
	return m_height;
}

void Texture::swapFrom(Texture& other) {
	std::swap(m_pData, other.m_pData);
	std::swap(m_width, other.m_width);
	std::swap(m_height, other.m_height);
	std::swap(m_format, other.m_format);
}

void Texture::updateRegion(uint32_t, uint32_t, uint32_t, uint32_t, const uint8_t*) {
	throw std::logic_error(
		"Texture::updateRegion: this texture cannot accept a partial upload");
}

void Texture::storeRegion(
		uint32_t x, uint32_t y, uint32_t width, uint32_t height, const uint8_t* pixels) {
	if ((m_format & FORMAT_HAS_MIPMAPS) != 0) {
		throw std::logic_error(
			"Texture::updateRegion: a mipmapped texture needs a full rebuild");
	}
	if ((m_format & ~FORMAT_SRGB) != FORMAT_8RGBA) {
		throw std::invalid_argument("Texture::updateRegion: only FORMAT_8RGBA is supported");
	}
	if (pixels == nullptr || width == 0 || height == 0 || x > m_width || y > m_height ||
		width > m_width - x || height > m_height - y) {
		throw std::invalid_argument("Texture::updateRegion: region is outside the texture");
	}
	if (m_pData == nullptr) {
		throw std::logic_error("Texture::updateRegion: texture has no CPU pixel buffer");
	}
	for (uint32_t row = 0; row < height; row++) {
		std::memcpy(m_pData + (static_cast<size_t>(y + row) * m_width + x) * 4,
					pixels + static_cast<size_t>(row) * width * 4,
					static_cast<size_t>(width) * 4);
	}
}

}  // namespace bird
