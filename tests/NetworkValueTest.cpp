#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <random>
#include <stdexcept>

#include "network/wire/NetValue.h"
#include "util/Utf8.h"

using namespace bird;

namespace {

NetValue integer(int64_t value) {
	NetValue made;
	made.integer = value;
	return made;
}
NetValue parts(double x, double y = 0.0, double z = 0.0, double w = 0.0) {
	NetValue made;
	made.parts[0] = x;
	made.parts[1] = y;
	made.parts[2] = z;
	made.parts[3] = w;
	return made;
}
NetValue text(std::string value) {
	NetValue made;
	made.text = std::move(value);
	return made;
}

/** Sends one value through the wire. */
NetValue travel(const NetValueType& type, const NetValue& value) {
	uint8_t buffer[1100] = {};
	BitWriter writer(buffer, sizeof(buffer));
	type.write(writer, value);
	EXPECT_LE(writer.bitCount(), type.maxBits());
	BitReader reader(buffer, writer.byteCount());
	NetValue out;
	EXPECT_TRUE(type.read(reader, out));
	EXPECT_TRUE(reader.exhausted());
	return out;
}

}  // namespace

TEST(NetValue, SurvivesTheWire) {
	EXPECT_EQ(travel(NetValueType::boolean(), integer(1)).integer, 1);
	const auto health = NetValueType::integer(-5, 100);
	EXPECT_EQ(health.maxBits(), 7u);
	for (int64_t value : {-5, 0, 100}) EXPECT_EQ(travel(health, integer(value)).integer, value);
	const auto wide = NetValueType::integer(INT64_MAX - UINT32_MAX, INT64_MAX);
	EXPECT_EQ(travel(wide, integer(INT64_MAX)).integer, INT64_MAX);

	EXPECT_EQ(travel(NetValueType::number(), parts(0.1)).parts[0], static_cast<double>(0.1f));
	const auto axis = NetValueType::number(NetQuant{-1.0f, 1.0f, 0.01f});
	EXPECT_EQ(axis.maxBits(), 8u);
	EXPECT_EQ(travel(axis, parts(0.0)).parts[0], 0.0);
	EXPECT_EQ(travel(axis, parts(7.0)).parts[0], 1.0);
	const NetValue place = travel(NetValueType::vector3(), parts(1.5, -2.5, 3.5));
	EXPECT_EQ(place.parts[1], -2.5);
	EXPECT_EQ(place.parts[2], 3.5);
	const NetValue turn = travel(NetValueType::rotation(), parts(0.0, 0.70710678, 0.0, 0.70710678));
	EXPECT_NEAR(turn.parts[1], 0.70710678, 0.002);
	EXPECT_NEAR(turn.parts[3], 0.70710678, 0.002);
	EXPECT_EQ(travel(NetValueType::text(8), text("h\xC3\xA9llo")).text, "h\xC3\xA9llo");
	EXPECT_EQ(travel(NetValueType::text(8), text("")).text, "");
}

TEST(NetValue, RefusesWhatDoesNotFit) {
	uint8_t buffer[64];
	BitWriter writer(buffer, sizeof(buffer));
	const auto health = NetValueType::integer(0, 100);
	EXPECT_THROW(health.write(writer, integer(101)), std::invalid_argument);
	EXPECT_THROW(health.write(writer, integer(-1)), std::invalid_argument);
	EXPECT_THROW(health.write(writer, integer(INT64_MIN)), std::invalid_argument);
	EXPECT_THROW(NetValueType::number().write(writer, parts(NAN)), std::invalid_argument);
	EXPECT_THROW(NetValueType::number().write(writer, parts(1.0e300)), std::invalid_argument);
	EXPECT_THROW(NetValueType::rotation().write(writer, parts(NAN)), std::invalid_argument);
	const auto word = NetValueType::text(4);
	EXPECT_THROW(word.write(writer, text("longer")), std::invalid_argument);
	EXPECT_THROW(word.write(writer, text("\xFF")), std::invalid_argument);
	EXPECT_THROW(word.write(writer, text(std::string("a\0b", 3))), std::invalid_argument);
	EXPECT_THROW(writeValues(writer, {health, health}, {integer(1)}), std::invalid_argument);

	EXPECT_THROW(NetValueType::integer(3, 3), std::invalid_argument);
	EXPECT_THROW(NetValueType::integer(INT64_MIN, INT64_MAX), std::invalid_argument);
	EXPECT_THROW(NetValueType::number(NetQuant{0.0f, 1.0f, -1.0f}), std::invalid_argument);
	EXPECT_THROW(NetValueType::text(0), std::invalid_argument);
	EXPECT_THROW(NetValueType::text(1001), std::invalid_argument);
}

TEST(NetValue, RejectsHostileData) {
	const auto readable = [](const NetValueType& type, std::vector<uint8_t> bytes) {
		BitReader reader(bytes.data(), bytes.size());
		NetValue out;
		return type.read(reader, out);
	};
	EXPECT_FALSE(readable(NetValueType::integer(0, 100), {101}));
	EXPECT_FALSE(readable(NetValueType::integer(0, 100), {}));
	EXPECT_FALSE(readable(NetValueType::number(), {0, 0, 0xC0, 0x7F}));	 // not a number
	EXPECT_FALSE(readable(NetValueType::number(NetQuant{-1.0f, 1.0f, 0.01f}), {201}));
	const auto word = NetValueType::text(200);	// an 8-bit length, then the bytes
	EXPECT_TRUE(readable(word, {2, 'h', 'i'}));
	EXPECT_FALSE(readable(word, {3, 'h', 'i'}));
	EXPECT_FALSE(readable(word, {201}));
	EXPECT_FALSE(readable(word, {1, 0}));
	EXPECT_FALSE(readable(word, {1, 0xC3}));

	// Whatever is accepted can be sent again, hence is safe to hand to a script.
	const NetSchema schema = {NetValueType::boolean(), NetValueType::integer(-3, 9),
			NetValueType::number(), NetValueType::rotation(), NetValueType::text(5)};
	std::mt19937 random(7);
	int accepted = 0;
	for (int round = 0; round < 20000; round++) {
		uint8_t bytes[16];
		for (uint8_t& byte : bytes) byte = static_cast<uint8_t>(random());
		BitReader reader(bytes, 1 + random() % sizeof(bytes));
		NetValues values;
		if (!readValues(reader, schema, values)) continue;
		accepted++;
		uint8_t again[32];
		BitWriter writer(again, sizeof(again));
		EXPECT_NO_THROW(writeValues(writer, schema, values));
	}
	EXPECT_GT(accepted, 100);
}

TEST(Utf8, PrintableTextCannotCommandATerminal) {
	for (const char* fine : {"Ada", "J\xc3\xb6rg", "\xe5\xb1\xb1\xe7\x94\xb0", "a\xc2\xa0""b"}) {
		EXPECT_TRUE(utf8::isPrintable(fine, 32)) << fine;
	}
	// Escape, delete, the one-character forms of escape sequences, line
	// separators, and marks that reverse the order of letters.
	for (const char* bad : {"\x1b[2J", "\x7f", "\xc2\x9b""2J", "\xc2\x9d", "\xe2\x80\xa8",
				 "a\xe2\x80\xae""b", "\xe2\x81\xa6"}) {
		EXPECT_FALSE(utf8::isPrintable(bad, 32));
	}
}

TEST(Utf8, RecognizesMalformedText) {
	EXPECT_TRUE(utf8::isValid(""));
	EXPECT_TRUE(utf8::isValid("Zo\xC3\xAB \xEF\xBF\xBD \xF0\x9F\x90\xA6"));
	for (const char* text : {"\xFF", "a\xC3", "\xC0\x80", "\xED\xA0\x80", "\x80z"}) {
		EXPECT_FALSE(utf8::isValid(text));
	}
}
