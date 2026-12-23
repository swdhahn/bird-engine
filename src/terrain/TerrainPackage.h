#ifndef BIRD_TERRAIN_TERRAINPACKAGE_H
#define BIRD_TERRAIN_TERRAINPACKAGE_H

#include <memory>
#include <string>

#include "../util/Memory.hpp"
#include "TerrainComponent.h"
#include "TerrainFormat.h"

namespace bird::terrain_package {

/** Captures a live terrain as package data. O(samples + texels). */
format::TerrainFileData capture(const TerrainComponent& terrain);

/** Height field (and apron) of a package. Any thread. */
std::shared_ptr<HeightField> heightField(const format::TerrainFileData& data);

/** Component settings of a package. Any thread. */
TerrainSettings settings(const format::TerrainFileData& data);

/** Material of a package; loads its layer textures. Main thread. */
std::shared_ptr<TerrainMaterial> material(const format::TerrainFileData& data);

/** A terrain ready to attach to a Scene. Main thread. */
_own<TerrainComponent> component(const format::TerrainFileData& data);

/**
 * Reads a package through the platform VFS. Any thread.
 * @throws std::runtime_error when the file is missing or malformed.
 */
format::TerrainFileData load(const std::string& path);

}  // namespace bird::terrain_package

#endif	// BIRD_TERRAIN_TERRAINPACKAGE_H
