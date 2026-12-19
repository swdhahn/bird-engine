#include "ImpostorAtlas.h"

#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace bird::impostor {

namespace {

constexpr char kMagic[4] = {'B', 'I', 'M', 'P'};
constexpr uint32_t kVersion = 1;
constexpr float kTwoPi = 6.28318530718f;

template <typename T>
void put(std::ofstream& out, const T& value) {
	out.write(reinterpret_cast<const char*>(&value), sizeof(T));
}

template <typename T>
bool get(std::ifstream& in, T& value) {
	return static_cast<bool>(in.read(reinterpret_cast<char*>(&value), sizeof(T)));
}

}  // namespace

uint32_t framesPerSide(FoliageImpostorMode mode) {
	switch (mode) {
		case FoliageImpostorMode::Billboard:
			return 4;
		case FoliageImpostorMode::Octahedral:
			return 8;
		case FoliageImpostorMode::None:
			break;
	}
	return 0;
}

Vector2 hemiOctEncode(const Vector3& direction) {
	Vector3 d(direction.x, std::max(direction.y, 0.0f), direction.z);
	const float sum = std::abs(d.x) + std::abs(d.y) + std::abs(d.z);
	if (sum <= 1e-8f) return Vector2(0.5f);
	d /= sum;
	return Vector2(d.x + d.z, d.x - d.z) * 0.5f + Vector2(0.5f);
}

Vector3 hemiOctDecode(const Vector2& uv) {
	const Vector2 o = uv * 2.0f - Vector2(1.0f);
	Vector3 d((o.x + o.y) * 0.5f, 0.0f, (o.x - o.y) * 0.5f);
	d.y = 1.0f - std::abs(d.x) - std::abs(d.z);
	return glm::normalize(d);
}

Vector3 frameDirection(FoliageImpostorMode mode, uint32_t x, uint32_t y) {
	const uint32_t n = framesPerSide(mode);
	if (n == 0) throw std::invalid_argument("impostor::frameDirection: no impostor mode");
	if (x >= n || y >= n)
		throw std::out_of_range("impostor::frameDirection: frame outside the grid");
	if (mode == FoliageImpostorMode::Billboard) {
		const float azimuth = kTwoPi * static_cast<float>(y * n + x) / static_cast<float>(n * n);
		return Vector3(std::cos(azimuth), 0.0f, std::sin(azimuth));
	}
	const float scale = 1.0f / static_cast<float>(n - 1);
	return hemiOctDecode(Vector2(static_cast<float>(x) * scale, static_cast<float>(y) * scale));
}

std::string cachePath(const std::string& modelPath, FoliageImpostorMode mode, uint32_t frameSize) {
	const char* tag = mode == FoliageImpostorMode::Octahedral ? "oct" : "bb";
	return modelPath + ".impostor." + tag + std::to_string(frameSize) + ".bird";
}

void writeFile(const std::string& path, const ImpostorAtlas& atlas) {
	const size_t expected = static_cast<size_t>(atlas.atlasSize()) * atlas.atlasSize() * 4;
	if (atlas.albedo.size() != expected || atlas.normal.size() != expected) {
		throw std::invalid_argument(
				"impostor::writeFile: pixel data does not match the atlas size");
	}
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if (!out) throw std::runtime_error("impostor::writeFile: cannot write " + path);
	out.write(kMagic, 4);
	put(out, kVersion);
	put(out, static_cast<uint32_t>(atlas.mode));
	put(out, atlas.framesPerSide);
	put(out, atlas.frameSize);
	put(out, atlas.center.x);
	put(out, atlas.center.y);
	put(out, atlas.center.z);
	put(out, atlas.radius);
	out.write(reinterpret_cast<const char*>(atlas.albedo.data()),
			static_cast<std::streamsize>(atlas.albedo.size()));
	out.write(reinterpret_cast<const char*>(atlas.normal.data()),
			static_cast<std::streamsize>(atlas.normal.size()));
	if (!out) throw std::runtime_error("impostor::writeFile: failed writing " + path);
}

std::optional<ImpostorAtlas> readFile(const std::string& path) {
	std::ifstream in(path, std::ios::binary);
	if (!in) return std::nullopt;
	char magic[4];
	if (!in.read(magic, 4) || std::memcmp(magic, kMagic, 4) != 0) return std::nullopt;
	uint32_t version = 0;
	uint32_t mode = 0;
	ImpostorAtlas atlas;
	if (!get(in, version) || version != kVersion || !get(in, mode) ||
			!get(in, atlas.framesPerSide) || !get(in, atlas.frameSize) ||
			!get(in, atlas.center.x) || !get(in, atlas.center.y) || !get(in, atlas.center.z) ||
			!get(in, atlas.radius)) {
		return std::nullopt;
	}
	if (mode < 1 || mode > 2 || atlas.framesPerSide == 0 || atlas.framesPerSide > 16 ||
			atlas.frameSize < 8 || atlas.frameSize > 1024 || !(atlas.radius > 0.0f)) {
		return std::nullopt;
	}
	atlas.mode = static_cast<FoliageImpostorMode>(mode);
	const size_t bytes = static_cast<size_t>(atlas.atlasSize()) * atlas.atlasSize() * 4;
	atlas.albedo.resize(bytes);
	atlas.normal.resize(bytes);
	if (!in.read(reinterpret_cast<char*>(atlas.albedo.data()),
				static_cast<std::streamsize>(bytes)) ||
			!in.read(reinterpret_cast<char*>(atlas.normal.data()),
					static_cast<std::streamsize>(bytes))) {
		return std::nullopt;
	}
	return atlas;
}

}  // namespace bird::impostor
