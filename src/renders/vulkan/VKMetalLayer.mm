#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>

#include "VKSurface.h"

namespace bird::vk {

namespace {

NSView* contentView(const NativeWindow& window) {
	return [reinterpret_cast<NSWindow*>(window.window) contentView];
}

}  // namespace

const void* attachMetalLayer(const NativeWindow& window) {
	NSView* view = contentView(window);
	if (![view.layer isKindOfClass:[CAMetalLayer class]]) {
		view.layer = [CAMetalLayer layer];
		view.wantsLayer = YES;
	}
	return view.layer;
}

void updateSurfaceScale(const NativeWindow& window, uint32_t framebufferWidth) {
	NSView* view = contentView(window);
	const CGFloat width = view.bounds.size.width;
	if (width > 0) view.layer.contentsScale = framebufferWidth / width;
}

}  // namespace bird::vk
