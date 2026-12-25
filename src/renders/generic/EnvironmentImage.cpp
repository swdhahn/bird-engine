#include "EnvironmentImage.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <stdexcept>

#include "../../platform/VFS.h"
#include "../../util/stb_image.h"

namespace bird {

namespace {

/** Appends an image file's pixels, whose size becomes that of `image`. */
void appendFile(EnvironmentImage& image, const std::string& path, bool bottomFirst) {
	const std::optional<std::vector<uint8_t>> bytes = platform::VFS::get().readFile(path);
	if (!bytes || bytes->empty()) {
		throw std::runtime_error("EnvironmentMap: failed to read " + path);
	}
	int width = 0;
	int height = 0;
	int channels = 0;
	stbi_set_flip_vertically_on_load(bottomFirst);
	const std::unique_ptr<float, void (*)(void*)> decoded(
			stbi_loadf_from_memory(bytes->data(), static_cast<int>(bytes->size()), &width,
					&height, &channels, 4),
			stbi_image_free);
	stbi_set_flip_vertically_on_load(false);
	if (!decoded || width <= 0 || height <= 0) {
		throw std::runtime_error("EnvironmentMap: failed to decode " + path);
	}
	image.width = static_cast<uint32_t>(width);
	image.height = static_cast<uint32_t>(height);
	const size_t count = static_cast<size_t>(width) * height * 4;
	image.pixels.insert(image.pixels.end(), decoded.get(), decoded.get() + count);
}

}  // namespace

EnvironmentImage loadEquirectangularImage(const std::string& path) {
	EnvironmentImage image;
	appendFile(image, path, true);
	return image;
}

EnvironmentImage loadCubemapImage(const std::array<std::string, 6>& paths) {
	EnvironmentImage image;
	for (const std::string& path : paths) {
		const uint32_t size = image.width;
		appendFile(image, path, false);
		if (image.width != image.height || (size != 0 && image.width != size)) {
			throw std::runtime_error(
					"EnvironmentMap: cubemap faces must be square and of one size: " + path);
		}
	}
	return image;
}

EnvironmentImage copyEquirectangularPixels(
		const float* pixels, uint32_t width, uint32_t height, uint32_t channels) {
	if (pixels == nullptr || width == 0 || height == 0) {
		throw std::invalid_argument(
				"EnvironmentMap: a pixel buffer and non-zero dimensions are required");
	}
	if (channels != 3 && channels != 4) {
		throw std::invalid_argument("EnvironmentMap: channels must be 3 (RGB) or 4 (RGBA)");
	}
	EnvironmentImage image{width, height, {}};
	const size_t count = static_cast<size_t>(width) * height;
	if (channels == 4) {
		image.pixels.assign(pixels, pixels + count * 4);
		return image;
	}
	image.pixels.resize(count * 4, 1.0f);
	for (size_t i = 0; i < count; i++) {
		std::copy_n(pixels + i * 3, 3, image.pixels.data() + i * 4);
	}
	return image;
}

}  // namespace bird
