#include "MLSwapChain.h"

#import <AppKit/AppKit.h>

#include <stdexcept>

#include "MLContext.h"

namespace bird::metal {

MLSwapChain::MLSwapChain(const NativeWindow& native) {
	if (native.system != WindowSystem::Cocoa || native.window == 0) {
		throw std::invalid_argument("MLSwapChain: the platform window is not an NSWindow");
	}
	NSWindow* window = (__bridge NSWindow*)reinterpret_cast<void*>(native.window);
	m_layer = [CAMetalLayer layer];
	m_layer.device = MLContext::current().device();
	m_layer.pixelFormat = kFormat;
	m_layer.framebufferOnly = YES;
	m_layer.maximumDrawableCount = MLContext::kFramesInFlight;
	m_layer.displaySyncEnabled = NO;  // like the OpenGL window's swap interval of 0
	m_layer.contentsScale = window.backingScaleFactor;
	window.contentView.layer = m_layer;
	window.contentView.wantsLayer = YES;
}

id<CAMetalDrawable> MLSwapChain::acquire(uint32_t width, uint32_t height) {
	const CGSize size = CGSizeMake(width, height);
	if (!CGSizeEqualToSize(m_layer.drawableSize, size)) m_layer.drawableSize = size;
	return [m_layer nextDrawable];
}

}  // namespace bird::metal
