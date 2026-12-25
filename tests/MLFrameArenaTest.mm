#include <gtest/gtest.h>

#include <cstring>

#include "renders/metal/MLFrameArena.h"

using bird::metal::MLFrameArena;
using bird::metal::MLSlice;

namespace {

class MLFrameArenaTest : public testing::Test {
   protected:
	void SetUp() override {
		m_device = MTLCreateSystemDefaultDevice();
		if (m_device == nil) GTEST_SKIP() << "no Metal device";
	}

	id<MTLDevice> m_device = nil;
};

}  // namespace

TEST_F(MLFrameArenaTest, SlicesAreAlignedAndApart) {
	MLFrameArena arena(m_device);
	const MLSlice first = arena.allocate(1);
	const MLSlice empty = arena.allocate(0);
	const MLSlice last = arena.allocate(MLFrameArena::kAlignment + 1);
	EXPECT_EQ(first.offset, 0u);
	EXPECT_EQ(empty.offset, MLFrameArena::kAlignment);
	EXPECT_EQ(last.offset, 2 * MLFrameArena::kAlignment);
	EXPECT_EQ(arena.usedBytes(), 4 * MLFrameArena::kAlignment);
	EXPECT_EQ(arena.blockCount(), 1u);
}

TEST_F(MLFrameArenaTest, UploadsKeepTheirContents) {
	MLFrameArena arena(m_device);
	const int a = 17;
	const int b = 42;
	const MLSlice first = arena.upload(&a, sizeof(a));
	const MLSlice second = arena.upload(&b, sizeof(b));
	EXPECT_EQ(std::memcmp(first.contents(), &a, sizeof(a)), 0);
	EXPECT_EQ(std::memcmp(second.contents(), &b, sizeof(b)), 0);
}

TEST_F(MLFrameArenaTest, GrowsByBlocksThatLaterFramesReuse) {
	MLFrameArena arena(m_device);
	const MLSlice first = arena.allocate(MLFrameArena::kBlockBytes);
	const MLSlice second = arena.allocate(2 * MLFrameArena::kBlockBytes);
	EXPECT_NE(first.buffer, second.buffer);
	EXPECT_GE(second.buffer.length, 2 * MLFrameArena::kBlockBytes);
	EXPECT_EQ(arena.blockCount(), 2u);
	EXPECT_EQ(arena.usedBytes(), 3 * MLFrameArena::kBlockBytes);

	arena.reset();
	EXPECT_EQ(arena.usedBytes(), 0u);
	EXPECT_EQ(arena.blockCount(), 2u);
	EXPECT_EQ(arena.allocate(16), first);

	arena.reset();	// the last frame left the second block alone
	EXPECT_EQ(arena.blockCount(), 1u);
}
