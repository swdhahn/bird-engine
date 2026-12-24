//
// Created by Seth Hahn on 11/17/22.
//

#include "GLTexture.h"

#include <cstring>
#include <stdexcept>

#include "GLApi.h"

#include "../GraphicsConstants.h"

namespace bird::gl {

GLTexture::GLTexture(uint8_t* pData, uint32_t width, uint32_t height,
					 TextureFormat format, uint32_t textureID)
	: Texture(pData, width, height, format), m_textureID(textureID) {}

GLTexture::~GLTexture() {
	glDeleteTextures(1, &m_textureID);
}

void GLTexture::bind() {
	glBindTexture(GL_TEXTURE_2D, m_textureID);
}

void GLTexture::unbind() {
	glBindTexture(GL_TEXTURE_2D, 0);
}

uint32_t GLTexture::getTextureID() {
	return m_textureID;
}

void GLTexture::swapFrom(Texture& other) {
	Texture::swapFrom(other);
	auto* otherGL = dynamic_cast<GLTexture*>(&other);
	if (!otherGL) return;
	std::swap(m_textureID, otherGL->m_textureID);
}

void GLTexture::updateRegion(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
							 const uint8_t* pixels) {
	if ((m_format & FORMAT_HAS_MIPMAPS) != 0) {
		throw std::logic_error(
			"GLTexture::updateRegion: a mipmapped texture needs a full rebuild");
	}
	if ((m_format & ~FORMAT_SRGB) != FORMAT_8RGBA) {
		throw std::invalid_argument("GLTexture::updateRegion: only FORMAT_8RGBA is supported");
	}
	if (pixels == nullptr || width == 0 || height == 0 || x > m_width || y > m_height ||
		width > m_width - x || height > m_height - y) {
		throw std::invalid_argument("GLTexture::updateRegion: region is outside the texture");
	}
	if (m_pData == nullptr) {
		throw std::logic_error("GLTexture::updateRegion: texture has no CPU pixel buffer");
	}
	bind();
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexSubImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(x), static_cast<GLint>(y),
					static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA,
					GL_UNSIGNED_BYTE, pixels);
	unbind();
	for (uint32_t row = 0; row < height; row++) {
		std::memcpy(m_pData + (static_cast<size_t>(y + row) * m_width + x) * 4,
					pixels + static_cast<size_t>(row) * width * 4,
					static_cast<size_t>(width) * 4);
	}
}

}  // namespace bird::gl
