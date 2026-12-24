#ifndef BIRD_FONT_H
#define BIRD_FONT_H

#include <memory>
#include <string>
#include <vector>

#include "../../build-tools/FormatHeaders.h"
#include "../../util/Constants.h"
#include "../../util/Math.h"
#include "../../util/Resource.h"

namespace bird {

class Texture;

/** One positioned glyph, in pixels relative to the line box's top-left. */
struct GlyphQuad {
	Vector2 position;
	Vector2 size;
	Vector2 uvMin;
	Vector2 uvMax;
};

/**
 * A font baked into a signed-distance-field atlas by AssetLoader::loadFont.
 * Glyphs scale to any pixel height without re-baking. Layout is CPU-only, so a Font without an atlas
 * (nullptr) remains valid for measurement and testing.
 */
class Font : public Resource {
   public:
	/**
	 * @param header - metrics and atlas dimensions from the .bird file.
	 * @param glyphs - exactly header.glyphCount entries.
	 * @param atlas - GPU texture of the atlas; may be nullptr.
	 * @throws std::invalid_argument on a version or size mismatch.
	 */
	Font(const format::FontHeader& header,
		 std::vector<format::FontGlyph> glyphs,
		 std::shared_ptr<Texture> atlas);
	/**
	 * Font with an explicit codepoint per glyph (format version 3).
	 * @param codepoints - strictly ascending, one per glyph.
	 * @throws std::invalid_argument on a size mismatch, unsorted or
	 *         duplicate codepoints, or no '?' glyph.
	 */
	Font(const format::FontHeader& header,
		 std::vector<format::FontGlyph> glyphs,
		 std::vector<uint32_t> codepoints, std::shared_ptr<Texture> atlas);
	~Font() override;

	void read() override;
	void write() override;

	const std::shared_ptr<Texture>& getAtlas() const;
	/** @return the UV of a fully covered texel, for untextured quads. */
	Vector2 getWhiteUV() const;
	/** @return ascent minus descent at the requested pixel height. */
	float getLineHeight(float pixelHeight) const;

	/**
	 * Lays out one line of UTF-8 text. Each codepoint without a baked glyph
	 * renders as a single '?' (malformed bytes too, one per byte).
	 * @param text - the line to lay out; newlines are not interpreted.
	 * @param pixelHeight - target font size in pixels.
	 * @return quads for visible glyphs; whitespace advances without a quad.
	 */
	std::vector<GlyphQuad> layoutLine(const std::string& text,
									  float pixelHeight) const;
	/** @return the line box size (total advance, line height) in pixels. */
	Vector2 measureLine(const std::string& text, float pixelHeight) const;
	/**
	 * Caret x positions for every byte boundary of a line: element i is the
	 * pen position before byte i, so the result has text.size() + 1
	 * entries. Bytes inside a multi-byte character share the position of
	 * the character's start. O(n).
	 */
	std::vector<float> caretOffsets(const std::string& text,
									float pixelHeight) const;
	/** Horizontal advance of one ASCII character at a pixel height. */
	float advance(char character, float pixelHeight) const;
	/** Horizontal advance of one codepoint at a pixel height. */
	float advanceCodepoint(uint32_t codepoint, float pixelHeight) const;
	/** True when the font has a glyph for the codepoint (no fallback). */
	bool hasGlyph(uint32_t codepoint) const;

	/**
	 * Swaps glyph metrics, header, and SDF atlas texture in place with `other`.
	 * When both fonts own an atlas texture, swaps the atlas GPU handles in place
	 * so cached Texture references also update immediately.
	 *
	 * @param other Freshly loaded Font to swap into *this.
	 */
	BIRD_NO_EXPORT void swapFrom(Font& other);

   private:
	const format::FontGlyph& glyphFor(uint32_t codepoint) const;
	/** Index of the codepoint's glyph, or -1. O(1) for ASCII, else O(log n). */
	int32_t findGlyph(uint32_t codepoint) const;
	float scaleFor(float pixelHeight) const;
	void validateAndIndex();

	format::FontHeader m_header;
	std::vector<format::FontGlyph> m_glyphs;
	/** Ascending codepoint of each glyph. */
	std::vector<uint32_t> m_codepoints;
	/** Glyph index for codepoints 0..127, -1 when absent. */
	int16_t m_asciiIndex[128];
	int32_t m_fallbackIndex = -1;
	std::shared_ptr<Texture> m_atlas;
};

}  // namespace bird

#endif	// !BIRD_FONT_H
