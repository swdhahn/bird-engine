//
// Created by Seth Hahn on 11/17/22.
//

#include "GLTexture.h"

#include <cstring>
#include <stdexcept>
#include <vector>

#include "../generic/PixelFormats.h"
#include "GLApi.h"
#include "GLCapabilities.h"

namespace bird::gl {

namespace {

/** Native OpenGL storage description resolved from a TextureFormat. */
struct GLFormatTriple {
	GLint internalFormat;
	GLenum layout;
	GLenum type;
};

GLFormatTriple resolveGLFormat(uint32_t format) {
	if (format & FORMAT_DEPTH24_STENCIL8) {
		return {GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8};
	}
	if (format & FORMAT_DEPTH32F) {
		return {GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT};
	}
	if (format & FORMAT_RGBA16F) return {GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT};
	if (format & FORMAT_RG16F) return {GL_RG16F, GL_RG, GL_HALF_FLOAT};

	// 8-bit data uploads in its real channel layout: treating 3-channel data
	// as RGBA reads past the end of the pixel buffer.
	const GLint internal = (format & FORMAT_SRGB) ? GL_SRGB8_ALPHA8 : GL_RGBA8;
	if (format & FORMAT_8RGB) return {internal, GL_RGB, GL_UNSIGNED_BYTE};
	if (format & FORMAT_8GA) return {internal, GL_RG, GL_UNSIGNED_BYTE};
	if (format & FORMAT_8G) return {internal, GL_RED, GL_UNSIGNED_BYTE};
	if (format & FORMAT_8RGBA) return {internal, GL_RGBA, GL_UNSIGNED_BYTE};
	throw std::invalid_argument("GLTexture: no storage format specified.");
}

/** Sets the four channel swizzles; core in desktop 3.3 and ES 3.0. */
void setSwizzle(GLint red, GLint green, GLint blue, GLint alpha) {
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, red);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, green);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, blue);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, alpha);
}

}  // namespace

std::shared_ptr<GLTexture> GLTexture::create(TextureDescription description) {
	const uint32_t width = description.width;
	const uint32_t height = description.height;
	const TextureFormat format = description.format;
	const bool depth = isDepthFormat(format);
	const bool mipmapped = (format & FORMAT_HAS_MIPMAPS) != 0;
	const GLCapabilities& caps = GLCapabilities::current();
	// ES and WebGL pair an internal format with one upload layout only, and
	// WebGL has no swizzles; uploading every 8-bit color image as RGBA
	// satisfies both and keeps sRGB, filtering and mipmaps available.
	const uint32_t channels = eightBitChannels(format);
	const bool expandToFour = caps.isEmbedded() && channels != 0 &&
							  channels != 4;
	const uint32_t uploadFormat =
		expandToFour
			? ((format & ~(FORMAT_8G | FORMAT_8GA | FORMAT_8RGB)) |
			   FORMAT_8RGBA)
			: static_cast<uint32_t>(format);
	const GLFormatTriple gl = resolveGLFormat(uploadFormat);

	uint32_t texID;
	glGenTextures(1, &texID);
	glBindTexture(GL_TEXTURE_2D, texID);

	const GLint wrap = description.clampToEdge ? GL_CLAMP_TO_EDGE : GL_REPEAT;
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);

	// ES and WebGL treat a depth texture as incomplete under LINEAR
	// filtering unless compare mode is on.
	const bool forceNearest =
		depth && !description.depthCompare && !caps.linearDepthFiltering;
	const GLint magFilter =
		(description.nearestFiltering || forceNearest) ? GL_NEAREST : GL_LINEAR;
	GLint minFilter = magFilter;
	if (mipmapped) {
		minFilter = description.nearestFiltering ? GL_NEAREST_MIPMAP_NEAREST
									   : GL_LINEAR_MIPMAP_LINEAR;
	}
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minFilter);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magFilter);

	if (description.depthCompare) {
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE,
						GL_COMPARE_REF_TO_TEXTURE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
	}

	std::vector<uint8_t> expanded;
	const uint8_t* upload = description.pixels.get();
	if (expandToFour) {
		if (description.pixels.get() != nullptr) {
			expanded = expandToRgba(description.pixels.get(), width, height, channels);
			upload = expanded.data();
		}
	} else if (format & FORMAT_8GA) {
		setSwizzle(GL_RED, GL_RED, GL_RED, GL_GREEN);
	} else if (format & FORMAT_8G) {
		setSwizzle(GL_RED, GL_RED, GL_RED, GL_ONE);
	}

	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, gl.internalFormat, width, height, 0,
				 gl.layout, gl.type, upload);
	if (mipmapped) glGenerateMipmap(GL_TEXTURE_2D);
	glBindTexture(GL_TEXTURE_2D, 0);

	return std::make_shared<GLTexture>(
			description.pixels.release(), width, height, format, texID);
}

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
