#ifndef BIRD_TESTS_INFINITEWORLDFIXTURE_H
#define BIRD_TESTS_INFINITEWORLDFIXTURE_H

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

#include "world/TerrainSplitter.h"
#include "world/WorldManifest.h"

/** A directory of its own per test, and small worlds with generated ground. */
class InfiniteWorld : public ::testing::Test {
   protected:
	InfiniteWorld() {
		const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
		directory = (std::filesystem::temp_directory_path() /
					 (std::string("bird_infinite_") + info->name()))
							.generic_string();
		std::filesystem::remove_all(directory);
		std::filesystem::create_directories(directory);
	}
	~InfiniteWorld() override {
		std::error_code ignored;
		std::filesystem::remove_all(directory, ignored);
	}

	/** Small cells (64 m, 4 m between samples), so whole worlds load quickly. */
	static bird::WorldManifest smallWorld() {
		bird::WorldManifest world;
		world.grid.cellSize = 64.0;
		world.terrain.loadRadius = 100.0f;
		bird::JsonValue parameters = bird::JsonValue::object();
		parameters.set("seed", 5);
		parameters.set("amplitude", 60.0);
		world.makeInfinite("noise", std::move(parameters));
		world.horizon.loadRadius = 300.0f;
		world.ringRadii = {700.0f, 2000.0f};
		world.blendWidth = 40.0f;
		world.ground.tileQuads = 16;
		world.ground.splatSize = 9;
		world.ground.look.chunkQuads = 8;
		world.ground.look.lodLevels = 2;
		return world;
	}

	/** An island of three cells in an L, 100 m above the generated ground. */
	bird::WorldManifest blendedWorld() const {
		bird::format::TerrainFileData terrain;
		terrain.width = terrain.depth = 33;
		terrain.spacing = 4.0f;
		terrain.minHeight = 90.0f;
		terrain.maxHeight = 130.0f;
		for (uint32_t z = 0; z < 33; z++) {
			for (uint32_t x = 0; x < 33; x++) {
				terrain.heights.push_back(
						static_cast<uint16_t>(32000.0 + 30000.0 * std::sin(x * 0.4 + z * 0.3)));
			}
		}
		terrain.splatWidth = terrain.splatHeight = 17;
		for (uint32_t i = 0; i < 17 * 17; i++)
			terrain.splat.insert(terrain.splat.end(), {0, 0, 0, 255});
		terrain.chunkQuads = 8;
		terrain.lodLevels = 2;
		bird::terrain_splitter::Settings settings;
		settings.tileQuads = 16;
		settings.horizonQuads = 8;
		settings.horizonSplat = 5;
		bird::terrain_splitter::splitToDirectory(
				terrain, bird::WorldVector3(0.0), directory, settings);
		bird::WorldManifest world = smallWorld();
		world.terrain.cells = world.horizon.cells = {{0, 0}, {1, 0}, {0, 1}};
		world.mode = bird::WorldMode::Blended;
		return world;
	}

	void write(const bird::WorldManifest& world) const {
		std::ofstream(directory + "/" + bird::WorldManifest::kFileName) << world.toJson();
	}

	std::string directory;
};

#endif	// BIRD_TESTS_INFINITEWORLDFIXTURE_H
