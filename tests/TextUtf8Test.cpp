// Issue #28: text is UTF-8, decoded per codepoint, never byte by byte.

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "FakeFont.h"
#include "renders/generic/Font.h"
#include "scene/2D/UITextEditState.h"
#include "util/Utf8.h"

using namespace bird;

namespace {

const std::string kEmDash = "\xE2\x80\x94";	 // U+2014

/** The fake font plus an em dash glyph (advance 9) and 'é' (advance 7). */
std::shared_ptr<Font> makeExtendedFont() {
	format::FontHeader header{};
	header.version = format::FONT_FORMAT_VERSION;
	header.bakedPixelHeight = 10.0f;
	header.ascent = 8.0f;
	header.descent = -2.0f;
	header.atlasWidth = 100;
	header.atlasHeight = 100;
	header.whiteTexelX = 1;
	header.whiteTexelY = 98;
	std::vector<format::FontGlyph> glyphs;
	std::vector<uint32_t> codepoints;
	for (uint32_t c = 32; c <= 126; ++c) {
		codepoints.push_back(c);
		glyphs.push_back(c == ' ' ? format::FontGlyph{0, 0, 0, 0, 0, 0, 3.0f}
								  : format::FontGlyph{10, 20, 14, 26, 0.5f, -6.0f, 5.0f});
	}
	codepoints.push_back(0xE9);
	glyphs.push_back({20, 20, 24, 26, 0.5f, -6.0f, 7.0f});
	codepoints.push_back(0x2014);
	glyphs.push_back({30, 20, 38, 26, 0.5f, -6.0f, 9.0f});
	header.firstCodepoint = codepoints.front();
	header.glyphCount = static_cast<uint32_t>(glyphs.size());
	return std::make_shared<Font>(header, std::move(glyphs), std::move(codepoints),
								  nullptr);
}

}  // namespace

TEST(Utf8, DecodesEncodesAndWalksBoundaries) {
	const std::string text = "a" + kEmDash + "\xC3\xA9" + "\xF0\x9F\x98\x80";
	size_t i = 0;
	EXPECT_EQ(utf8::decode(text, i), U'a');
	EXPECT_EQ(utf8::decode(text, i), 0x2014u);
	EXPECT_EQ(utf8::decode(text, i), 0xE9u);
	EXPECT_EQ(utf8::decode(text, i), 0x1F600u);
	EXPECT_EQ(i, text.size());
	EXPECT_EQ(utf8::encode(0x2014), kEmDash);
	EXPECT_EQ(utf8::next(text, 1), 4u);
	EXPECT_EQ(utf8::previous(text, 4), 1u);
	EXPECT_EQ(utf8::previous(text, text.size()), text.size() - 4);
	// Never cut a character in half.
	EXPECT_EQ(utf8::truncationPoint(text, 3), 1u);
	EXPECT_EQ(utf8::truncationPoint(text, 4), 4u);
}

TEST(Utf8, MalformedBytesBecomeOneReplacementEach) {
	const std::string bad = std::string("\x80\xE2\x80", 3) + "x" +
							std::string("\xC0\xAF", 2);	 // stray, cut, overlong
	std::vector<uint32_t> decoded;
	for (size_t i = 0; i < bad.size();) decoded.push_back(utf8::decode(bad, i));
	ASSERT_EQ(decoded.size(), 6u);
	EXPECT_EQ(decoded[0], utf8::kReplacementCharacter);
	EXPECT_EQ(decoded[3], U'x');
	EXPECT_EQ(decoded[4], utf8::kReplacementCharacter);
}

TEST(FontUtf8, EmDashIsOneGlyphNotThreeQuestionMarks) {
	auto font = makeExtendedFont();
	const std::string name = "Pit " + kEmDash + " boss";
	// 3 + 1 space + dash + 1 space + 4 = 10 glyphs; spaces draw no quad.
	EXPECT_EQ(font->layoutLine(name, 10.0f).size(), 8u);
	EXPECT_FLOAT_EQ(font->measureLine(kEmDash, 10.0f).x, 9.0f);
	EXPECT_TRUE(font->hasGlyph(0x2014));
	EXPECT_FALSE(font->hasGlyph(0x4E2D));
	// A character the font lacks is one '?' (advance 5), not three.
	EXPECT_FLOAT_EQ(font->measureLine("\xE4\xB8\xAD", 10.0f).x, 5.0f);
}

TEST(FontUtf8, CaretOffsetsShareTheCharacterStart) {
	auto font = makeExtendedFont();
	const std::string text = "a" + kEmDash + "b";
	const std::vector<float> offsets = font->caretOffsets(text, 10.0f);
	ASSERT_EQ(offsets.size(), text.size() + 1);
	EXPECT_FLOAT_EQ(offsets[1], 5.0f);	// before the dash
	EXPECT_FLOAT_EQ(offsets[2], 5.0f);	// inside it
	EXPECT_FLOAT_EQ(offsets[3], 5.0f);
	EXPECT_FLOAT_EQ(offsets[4], 14.0f);	 // after it
	EXPECT_FLOAT_EQ(offsets[5], 19.0f);
}

TEST(FontUtf8, ContiguousFontsStillLoad) {
	auto font = test::makeFakeFont();
	EXPECT_TRUE(font->hasGlyph('A'));
	EXPECT_FALSE(font->hasGlyph(0xE9));
	EXPECT_FLOAT_EQ(font->measureLine("\xC3\xA9", 10.0f).x, 5.0f);	 // one '?'
}

TEST(TextEditUtf8, CaretAndDeletionStepWholeCharacters) {
	UITextEditState state;
	state.setText("a" + kEmDash + "b");
	state.moveLeft(false, false);	// before 'b'
	EXPECT_EQ(state.caret(), 4u);
	state.moveLeft(false, false);	// before the dash, not inside it
	EXPECT_EQ(state.caret(), 1u);
	state.moveRight(false, false);
	EXPECT_EQ(state.caret(), 4u);
	EXPECT_TRUE(state.backspace(false));  // removes all three bytes
	EXPECT_EQ(state.text(), "ab");
}

TEST(TextEditUtf8, LengthLimitNeverSplitsACharacter) {
	UITextEditState state(4);
	state.setText("ab" + kEmDash);	// 5 bytes into a 4-byte limit
	EXPECT_EQ(state.text(), "ab");
	state.insert(kEmDash);	// 2 + 3 > 4: rejected whole
	EXPECT_EQ(state.text(), "ab");
}
