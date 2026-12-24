//
// Created by Seth Hahn on 2/18/24.
//

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

#include "../world/TerrainSplitter.h"
#include "AssetLoader.h"
#include "WorldMap.h"

namespace {

void printUsage(const char* argv0) {
	std::cerr << "Usage: " << argv0 << " [--file <asset-path> | --dir <assets-dir>] [--force]\n"
			  << "       " << argv0
			  << " --split-terrain <terrain.bird> <world-dir> [--tile-quads <n>] [--surround]\n"
			  << "       " << argv0 << " --new-world <world-dir> [--seed <n>]\n"
			  << "       " << argv0
			  << " --world-map <world-dir> <map.bmp> [--size <meters>] [--pixels <n>]"
			  << " [--center <x> <z>] [--seed <n>]\n";
}

/** Cuts a terrain package, centered on the origin, into a streamed world. */
int splitTerrain(int argc, char* argv[]) {
	bird::terrain_splitter::Settings settings;
	try {
		bool valid = argc >= 4;
		for (int i = 4; valid && i < argc; i++) {
			const std::string option = argv[i];
			if (option == "--surround") {
				settings.surround = true;
			} else if (option == "--tile-quads" && i + 1 < argc) {
				settings.tileQuads = static_cast<uint32_t>(std::stoul(argv[++i]));
			} else {
				valid = false;
			}
		}
		if (!valid) {
			printUsage(argv[0]);
			return 1;
		}
		const bird::format::TerrainFileData terrain = bird::format::readTerrainFile(argv[2]);
		const bird::WorldVector3 origin(-0.5 * (terrain.width - 1) * terrain.spacing, 0.0,
				-0.5 * (terrain.depth - 1) * terrain.spacing);
		const bird::WorldManifest world =
				bird::terrain_splitter::splitToDirectory(terrain, origin, argv[3], settings);
		std::cout << "Wrote " << world.terrain.cells.size() << " cells to " << argv[3] << std::endl;
		return 0;
	} catch (const std::exception& error) {
		std::cerr << error.what() << std::endl;
		return 1;
	}
}

/** Writes the manifest of a world whose ground is generated in every direction. */
int newWorld(int argc, char* argv[]) {
	const bool seeded = argc == 5 && std::string(argv[3]) == "--seed";
	if (argc != 3 && !seeded) {
		printUsage(argv[0]);
		return 1;
	}
	try {
		const std::filesystem::path path =
				std::filesystem::path(argv[2]) / bird::WorldManifest::kFileName;
		if (std::filesystem::exists(path)) {
			throw std::runtime_error(path.string() + " exists already");
		}
		bird::JsonValue parameters = bird::JsonValue::object();
		if (seeded) parameters.set("seed", static_cast<uint32_t>(std::stoul(argv[4])));
		bird::WorldManifest world;
		world.makeInfinite("noise", std::move(parameters));
		std::filesystem::create_directories(path.parent_path());
		std::ofstream out(path, std::ios::binary);
		out << world.toJson();
		out.close();
		if (!out) throw std::runtime_error("cannot write " + path.string());
		std::cout << "Wrote " << path.string() << std::endl;
		return 0;
	} catch (const std::exception& error) {
		std::cerr << error.what() << std::endl;
		return 1;
	}
}

/** Draws a world's generated ground as seen from above. */
int worldMap(int argc, char* argv[]) {
	try {
		bird::world_map::Settings settings;
		bool valid = argc >= 4;
		for (int i = 4; valid && i < argc; i++) {
			const std::string option = argv[i];
			if (option == "--size" && i + 1 < argc) {
				settings.size = std::stod(argv[++i]);
			} else if (option == "--pixels" && i + 1 < argc) {
				settings.pixels = std::stoi(argv[++i]);
			} else if (option == "--center" && i + 2 < argc) {
				settings.center.x = std::stod(argv[++i]);
				settings.center.y = std::stod(argv[++i]);
			} else if (option == "--seed" && i + 1 < argc) {
				settings.seed = static_cast<uint32_t>(std::stoul(argv[++i]));
			} else {
				valid = false;
			}
		}
		if (!valid) {
			printUsage(argv[0]);
			return 1;
		}
		std::cout << bird::world_map::draw(argv[2], argv[3], settings) << std::endl;
		return 0;
	} catch (const std::exception& error) {
		std::cerr << error.what() << std::endl;
		return 1;
	}
}

}  // namespace

int main(int argc, char* argv[]) {
	if (argc > 1 && std::string(argv[1]) == "--split-terrain") return splitTerrain(argc, argv);
	if (argc > 1 && std::string(argv[1]) == "--new-world") return newWorld(argc, argv);
	if (argc > 1 && std::string(argv[1]) == "--world-map") return worldMap(argc, argv);

	std::string singleFile;
	std::string directory = "assets";
	bool force = false;

	for (int i = 1; i < argc; ++i) {
		const std::string arg = argv[i];
		if (arg == "--file") {
			if (i + 1 >= argc) {
				std::cerr << "Missing path argument for --file" << std::endl;
				printUsage(argv[0]);
				return 1;
			}
			singleFile = argv[++i];
		} else if (arg == "--dir") {
			if (i + 1 >= argc) {
				std::cerr << "Missing path argument for --dir" << std::endl;
				printUsage(argv[0]);
				return 1;
			}
			directory = argv[++i];
		} else if (arg == "--force") {
			force = true;
		} else if (arg == "--help" || arg == "-h") {
			printUsage(argv[0]);
			return 0;
		} else {
			std::cerr << "Unknown argument: " << arg << std::endl;
			printUsage(argv[0]);
			return 1;
		}
	}

	bird::AssetLoader loader;

	if (!singleFile.empty()) {
		if (!loader.compileFile(singleFile, force)) {
			std::cerr << "Asset failed to compile: " << singleFile << std::endl;
			return 1;
		}
		return 0;
	}

	const size_t failures = loader.init(directory, force);
	if (failures > 0) {
		std::cerr << failures << " asset(s) failed to compile" << std::endl;
		return 1;
	}
	return 0;
}
