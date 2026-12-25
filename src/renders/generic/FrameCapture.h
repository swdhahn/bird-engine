#ifndef BIRD_FRAME_CAPTURE_H
#define BIRD_FRAME_CAPTURE_H

#include <cstdint>
#include <string>

namespace bird {

/**
 * Development aid: when BIRD_CAPTURE names a file, the finished frame number
 * BIRD_CAPTURE_FRAME (default 60) is written there as a binary PPM.
 */
class FrameCapture {
   public:
	/** Counts a finished frame. @return True when it is the one to write. */
	static bool isDue();

	enum class RowOrder : uint8_t { TopFirst, BottomFirst };
	/**
	 * Writes the frame isDue() announced.
	 * @param pixels Tightly packed, 4 bytes per pixel; the fourth is ignored.
	 * @param blueFirst True for BGRA, false for RGBA.
	 */
	static void write(const uint8_t* pixels, uint32_t width, uint32_t height, RowOrder order,
			bool blueFirst = false);
};

}  // namespace bird

#endif	// BIRD_FRAME_CAPTURE_H
