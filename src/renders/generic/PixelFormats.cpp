#include "PixelFormats.h"

#include <cstddef>

#include "Texture.h"

namespace bird {

uint32_t eightBitChannels(uint32_t format) {
	if (format & FORMAT_8RGBA) return 4;
	if (format & FORMAT_8RGB) return 3;
	if (format & FORMAT_8GA) return 2;
	if (format & FORMAT_8G) return 1;
	return 0;
}

std::vector<uint8_t> expandToRgba(
		const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t channels) {
	const size_t count = static_cast<size_t>(width) * height;
	std::vector<uint8_t> rgba(count * 4);
	for (size_t i = 0; i < count; i++) {
		const uint8_t* source = pixels + i * channels;
		uint8_t* target = rgba.data() + i * 4;
		const bool gray = channels < 3;
		target[0] = source[0];
		target[1] = gray ? source[0] : source[1];
		target[2] = gray ? source[0] : source[2];
		target[3] = (channels == 2) ? source[1] : (channels == 4) ? source[3] : 255;
	}
	return rgba;
}

}  // namespace bird
