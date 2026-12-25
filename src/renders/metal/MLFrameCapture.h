#ifndef BIRD_ML_FRAME_CAPTURE_H
#define BIRD_ML_FRAME_CAPTURE_H

#include <cstdint>

#include "MLApi.h"

namespace bird::metal {

/**
 * Development aid: when BIRD_CAPTURE names a file, the finished frame number
 * BIRD_CAPTURE_FRAME (default 60) goes there as a binary PPM instead of to
 * the window, whose images cannot be read back.
 */
namespace frame_capture {

/** Whether this frame is the one to write. */
bool isRequested(uint64_t frame);

/** A readable target in the window's format. */
id<MTLTexture> createTarget(uint32_t width, uint32_t height);

/** Submits the frame, waits for it and writes the target. */
void write(id<MTLTexture> target);

}  // namespace frame_capture

}  // namespace bird::metal

#endif	// BIRD_ML_FRAME_CAPTURE_H
