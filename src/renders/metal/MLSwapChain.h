#ifndef BIRD_ML_SWAP_CHAIN_H
#define BIRD_ML_SWAP_CHAIN_H

#include <cstdint>

#include "../Window.h"
#include "MLApi.h"

namespace bird::metal {

/** The images a window shows, through a CAMetalLayer on its content view. */
class MLSwapChain {
   public:
	/** 8-bit color that holds display values: tone mapping encodes them. */
	static constexpr MTLPixelFormat kFormat = MTLPixelFormatBGRA8Unorm;

	/**
	 * @param window From Window::nativeWindow().
	 * @throws std::invalid_argument when it is not a Cocoa window.
	 */
	explicit MLSwapChain(const NativeWindow& window);

	/**
	 * Takes the next image, resized to the given pixels. Blocks while every
	 * image is waiting to be shown, so call it as late as possible.
	 * @return nil when the system has none to give, as for a hidden window.
	 */
	id<CAMetalDrawable> acquire(uint32_t width, uint32_t height);

   private:
	CAMetalLayer* m_layer;
};

}  // namespace bird::metal

#endif	// BIRD_ML_SWAP_CHAIN_H
