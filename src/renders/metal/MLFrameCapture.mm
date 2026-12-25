#include "MLFrameCapture.h"

#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "../../platform/Log.h"
#include "MLContext.h"
#include "MLSwapChain.h"

namespace bird::metal::frame_capture {

bool isRequested(uint64_t frame) {
	static const bool enabled = std::getenv("BIRD_CAPTURE") != nullptr;
	static const uint64_t target = [] {
		const char* value = std::getenv("BIRD_CAPTURE_FRAME");
		return value ? std::strtoull(value, nullptr, 10) : 60ull;
	}();
	return enabled && frame == target;
}

id<MTLTexture> createTarget(uint32_t width, uint32_t height) {
	MTLTextureDescriptor* description =
			[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MLSwapChain::kFormat
															   width:width
															  height:height
														   mipmapped:NO];
	description.storageMode = MTLStorageModeShared;
	description.usage = MTLTextureUsageRenderTarget;
	return [MLContext::current().device() newTextureWithDescriptor:description];
}

void write(id<MTLTexture> target) {
	MLContext::current().finish();
	const size_t width = target.width;
	const size_t height = target.height;
	std::vector<uint8_t> pixels(width * height * 4);
	[target getBytes:pixels.data()
			bytesPerRow:width * 4
			 fromRegion:MTLRegionMake2D(0, 0, width, height)
			mipmapLevel:0];

	std::vector<char> rgb(width * height * 3);
	for (size_t i = 0; i < width * height; i++) {
		for (size_t channel = 0; channel < 3; channel++) {
			rgb[i * 3 + channel] = static_cast<char>(pixels[i * 4 + 2 - channel]);	// from BGRA
		}
	}
	const char* path = std::getenv("BIRD_CAPTURE");
	std::ofstream out(path, std::ios::binary);
	out << "P6\n" << width << " " << height << "\n255\n";
	out.write(rgb.data(), static_cast<std::streamsize>(rgb.size()));
	out.flush();
	platform::log(out ? platform::LogLevel::Info : platform::LogLevel::Error,
			std::string(out ? "Captured a frame to " : "Cannot write the captured frame to ") +
					path);
}

}  // namespace bird::metal::frame_capture
