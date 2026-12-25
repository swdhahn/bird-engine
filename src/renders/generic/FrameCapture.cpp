#include "FrameCapture.h"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <vector>

namespace bird {

bool FrameCapture::isDue() {
	static const bool requested = std::getenv("BIRD_CAPTURE") != nullptr;
	if (!requested) return false;
	static const uint64_t target = [] {
		const char* frame = std::getenv("BIRD_CAPTURE_FRAME");
		return frame ? std::strtoull(frame, nullptr, 10) : 60ull;
	}();
	static uint64_t frame = 0;
	return frame++ == target;
}

void FrameCapture::write(const uint8_t* pixels, uint32_t width, uint32_t height, RowOrder order,
		bool blueFirst) {
	const char* path = std::getenv("BIRD_CAPTURE");
	std::ofstream out(path, std::ios::binary);
	out << "P6\n" << width << " " << height << "\n255\n";
	std::vector<char> rgb(static_cast<size_t>(width) * 3);
	for (uint32_t row = 0; row < height; row++) {
		const uint32_t from = order == RowOrder::TopFirst ? row : height - 1 - row;
		const uint8_t* source = pixels + static_cast<size_t>(from) * width * 4;
		for (uint32_t x = 0; x < width; x++) {
			rgb[x * 3 + 0] = static_cast<char>(source[x * 4 + (blueFirst ? 2 : 0)]);
			rgb[x * 3 + 1] = static_cast<char>(source[x * 4 + 1]);
			rgb[x * 3 + 2] = static_cast<char>(source[x * 4 + (blueFirst ? 0 : 2)]);
		}
		out.write(rgb.data(), static_cast<std::streamsize>(rgb.size()));
	}
	std::cout << "Captured the frame to " << path << std::endl;
}

}  // namespace bird
