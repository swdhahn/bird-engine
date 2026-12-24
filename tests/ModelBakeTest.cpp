#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "AssetLoader.h"

namespace fs = std::filesystem;

namespace {

/*
 * One triangle (generated, embedded buffer) with glTF-native UVs:
 * position (0,0,0) -> v 0.25, (1,0,0) -> v 0.25, (0,1,0) -> v 0.75.
 * glTF puts UV (0,0) at the image's top-left corner.
 */
const char* const kUvTriangle =
		R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],)"
		R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":)"
		R"({"POSITION":0,"TEXCOORD_0":1}}]}],"accessors":[{"bufferView":0,)"
		R"("componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],)"
		R"("max":[1,1,0]},{"bufferView":1,"componentType":5126,"count":3,)"
		R"("type":"VEC2"}],"bufferViews":[{"buffer":0,"byteOffset":0,)"
		R"("byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":24}],)"
		R"("buffers":[{"byteLength":60,"uri":"data:application/octet-stream;)"
		R"(base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAgD4AAIA/)"
		R"(AACAPgAAAAAAAEA/"}]})";

template <typename T>
T readValue(std::ifstream& in) {
	T value{};
	in.read(reinterpret_cast<char*>(&value), sizeof(T));
	return value;
}

struct BakedStream {
	uint32_t count = 0;
	uint8_t components = 0;
	std::vector<float> values;
};

BakedStream readStream(std::ifstream& in) {
	BakedStream stream;
	stream.count = readValue<uint32_t>(in);
	stream.components = readValue<uint8_t>(in);
	stream.values.resize(static_cast<size_t>(stream.count) * stream.components);
	in.read(reinterpret_cast<char*>(stream.values.data()), stream.values.size() * sizeof(float));
	return stream;
}

/** Positions and UVs of the first mesh in a baked .bird model. */
void readFirstMesh(const fs::path& baked, BakedStream& positions, BakedStream& uvs) {
	std::ifstream in(baked, std::ios::binary);
	ASSERT_TRUE(in.is_open()) << baked;
	ASSERT_GE(readValue<uint16_t>(in), 1);	// mesh count
	readValue<uint16_t>(in);				// material index
	readValue<uint32_t>(in);				// extra streams
	const uint32_t indexCount = readValue<uint32_t>(in);
	in.seekg(indexCount * sizeof(uint32_t), std::ios::cur);
	positions = readStream(in);
	readStream(in);	 // normals
	uvs = readStream(in);
	ASSERT_TRUE(in.good());
}

struct TempModel {
	fs::path dir;
	fs::path model;

	TempModel() {
		dir = fs::temp_directory_path() /
			  ("bird_model_bake_" +
					  std::to_string(::testing::UnitTest::GetInstance()->random_seed()));
		fs::remove_all(dir);
		fs::create_directories(dir);
		model = dir / "uv.gltf";
		std::ofstream(model) << kUvTriangle;
	}
	~TempModel() {
		fs::remove_all(dir);
	}
};

}  // namespace

TEST(ModelBake, GltfUvsKeepTheirTopLeftOrigin) {
	TempModel temp;
	bird::AssetLoader loader;
	ASSERT_TRUE(loader.compileFile(temp.model.string(), /*force=*/true));

	BakedStream positions, uvs;
	readFirstMesh(temp.model.string() + ".bird", positions, uvs);
	ASSERT_EQ(uvs.count, 3u);
	ASSERT_EQ(uvs.components, 2);
	for (uint32_t v = 0; v < positions.count; v++) {
		const float y = positions.values[v * 3 + 1];
		// Textures are stored top row first, so baked v must equal glTF's.
		EXPECT_NEAR(uvs.values[v * 2 + 1], y > 0.5f ? 0.75f : 0.25f, 1e-6f) << "vertex " << v;
	}
}

TEST(ModelBake, BakesFromAnOlderImportVersionAreRebaked) {
	TempModel temp;
	bird::AssetLoader loader;
	ASSERT_TRUE(loader.compileFile(temp.model.string(), /*force=*/true));
	const fs::path stamp = temp.model.string() + ".bake-version";
	ASSERT_TRUE(fs::exists(stamp));

	std::ofstream(stamp, std::ios::trunc) << "1\n";	 // pre-fix bake
	ASSERT_TRUE(loader.compileFile(temp.model.string(), /*force=*/false));
	int version = 0;
	std::ifstream(stamp) >> version;
	EXPECT_GE(version, 2);

	fs::remove(stamp);	// bakes from before the stamp existed
	ASSERT_TRUE(loader.compileFile(temp.model.string(), /*force=*/false));
	EXPECT_TRUE(fs::exists(stamp));
}
