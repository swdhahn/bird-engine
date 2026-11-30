#include "Font.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>

#include "../../util/Utf8.h"
#include "Texture.h"

namespace bird {

namespace {
constexpr uint32_t kFallbackCodepoint = '?';
}

Font::Font(const format::FontHeader& header,
		   std::vector<format::FontGlyph> glyphs,
		   std::shared_ptr<Texture> atlas)
	: m_header(header), m_glyphs(std::move(glyphs)), m_atlas(std::move(atlas)) {
	// Contiguous layout (format 2, and tests): firstCodepoint onwards.
	m_codepoints.resize(m_glyphs.size());
	for (size_t i = 0; i < m_codepoints.size(); ++i) {
		m_codepoints[i] = m_header.firstCodepoint + static_cast<uint32_t>(i);
	}
	validateAndIndex();
}

Font::Font(const format::FontHeader& header,
		   std::vector<format::FontGlyph> glyphs,
		   std::vector<uint32_t> codepoints, std::shared_ptr<Texture> atlas)
	: m_header(header),
	  m_glyphs(std::move(glyphs)),
	  m_codepoints(std::move(codepoints)),
	  m_atlas(std::move(atlas)) {
	if (m_codepoints.size() != m_glyphs.size()) {
		throw std::invalid_argument("Font: one codepoint per glyph required");
	}
	validateAndIndex();
}

void Font::validateAndIndex() {
	if (m_header.version < format::FONT_FORMAT_MIN_VERSION ||
		m_header.version > format::FONT_FORMAT_VERSION) {
		throw std::invalid_argument("Font: unsupported format version");
	}
	if (m_header.glyphCount == 0 || m_glyphs.size() != m_header.glyphCount) {
		throw std::invalid_argument("Font: glyph count mismatch");
	}
	if (m_header.atlasWidth == 0 || m_header.atlasHeight == 0 ||
		m_header.bakedPixelHeight <= 0.0f) {
		throw std::invalid_argument("Font: invalid atlas or pixel height");
	}
	for (size_t i = 1; i < m_codepoints.size(); ++i) {
		if (m_codepoints[i] <= m_codepoints[i - 1]) {
			throw std::invalid_argument(
				"Font: codepoints must be strictly ascending");
		}
	}
	std::fill(std::begin(m_asciiIndex), std::end(m_asciiIndex),
			  static_cast<int16_t>(-1));
	for (size_t i = 0; i < m_codepoints.size() && m_codepoints[i] < 128; ++i) {
		m_asciiIndex[m_codepoints[i]] = static_cast<int16_t>(i);
	}
	m_fallbackIndex = findGlyph(kFallbackCodepoint);
	if (m_fallbackIndex < 0) {
		throw std::invalid_argument("Font: fallback glyph '?' is not baked");
	}
}

Font::~Font() {}

void Font::read() {}
void Font::write() {}

const std::shared_ptr<Texture>& Font::getAtlas() const {
	return m_atlas;
}

Vector2 Font::getWhiteUV() const {
	return Vector2((m_header.whiteTexelX + 0.5f) / m_header.atlasWidth,
				   (m_header.whiteTexelY + 0.5f) / m_header.atlasHeight);
}

float Font::scaleFor(float pixelHeight) const {
	return pixelHeight / m_header.bakedPixelHeight;
}

float Font::getLineHeight(float pixelHeight) const {
	return (m_header.ascent - m_header.descent) * scaleFor(pixelHeight);
}

int32_t Font::findGlyph(uint32_t codepoint) const {
	if (codepoint < 128) return m_asciiIndex[codepoint];
	const auto it =
		std::lower_bound(m_codepoints.begin(), m_codepoints.end(), codepoint);
	if (it == m_codepoints.end() || *it != codepoint) return -1;
	return static_cast<int32_t>(it - m_codepoints.begin());
}

bool Font::hasGlyph(uint32_t codepoint) const {
	return findGlyph(codepoint) >= 0;
}

const format::FontGlyph& Font::glyphFor(uint32_t codepoint) const {
	const int32_t index = findGlyph(codepoint);
	return m_glyphs[static_cast<size_t>(index >= 0 ? index : m_fallbackIndex)];
}

std::vector<GlyphQuad> Font::layoutLine(const std::string& text,
										float pixelHeight) const {
	const float scale = scaleFor(pixelHeight);
	const float baseline = m_header.ascent * scale;
	const Vector2 atlasSize(m_header.atlasWidth, m_header.atlasHeight);

	std::vector<GlyphQuad> quads;
	quads.reserve(text.size());
	float pen = 0.0f;
	for (size_t i = 0; i < text.size();) {
		const format::FontGlyph& glyph = glyphFor(utf8::decode(text, i));
		const Vector2 pixelMin(glyph.atlasX0, glyph.atlasY0);
		const Vector2 pixelMax(glyph.atlasX1, glyph.atlasY1);
		if (pixelMax.x > pixelMin.x && pixelMax.y > pixelMin.y) {
			quads.push_back(
				{Vector2(pen + glyph.offsetX * scale,
						 baseline + glyph.offsetY * scale),
				 (pixelMax - pixelMin) * scale, pixelMin / atlasSize,
				 pixelMax / atlasSize});
		}
		pen += glyph.advance * scale;
	}
	return quads;
}

float Font::advance(char character, float pixelHeight) const {
	return advanceCodepoint(static_cast<unsigned char>(character), pixelHeight);
}

float Font::advanceCodepoint(uint32_t codepoint, float pixelHeight) const {
	return glyphFor(codepoint).advance * scaleFor(pixelHeight);
}

std::vector<float> Font::caretOffsets(const std::string& text,
									  float pixelHeight) const {
	const float scale = scaleFor(pixelHeight);
	std::vector<float> offsets;
	offsets.reserve(text.size() + 1);
	float pen = 0.0f;
	for (size_t i = 0; i < text.size();) {
		const size_t start = i;
		const float advance = glyphFor(utf8::decode(text, i)).advance * scale;
		// Every byte of the character sits at the character's start.
		for (size_t b = start; b < i; ++b) offsets.push_back(pen);
		pen += advance;
	}
	offsets.push_back(pen);
	return offsets;
}

Vector2 Font::measureLine(const std::string& text, float pixelHeight) const {
	float width = 0.0f;
	for (size_t i = 0; i < text.size();) {
		width += glyphFor(utf8::decode(text, i)).advance;
	}
	return Vector2(width * scaleFor(pixelHeight), getLineHeight(pixelHeight));
}

void Font::swapFrom(Font& other) {
	std::swap(m_header, other.m_header);
	std::swap(m_glyphs, other.m_glyphs);
	std::swap(m_codepoints, other.m_codepoints);
	std::swap(m_asciiIndex, other.m_asciiIndex);
	std::swap(m_fallbackIndex, other.m_fallbackIndex);
	if (m_atlas && other.m_atlas) {
		m_atlas->swapFrom(*other.m_atlas);
	} else {
		std::swap(m_atlas, other.m_atlas);
	}
}

}  // namespace bird
