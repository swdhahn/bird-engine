add_library(
  terrain OBJECT
  HeightmapFormat.h
  HeightField.h
  HeightField.cpp
  TerrainNoise.h
  TerrainNoise.cpp
  TerrainGenerator.h
  TerrainGenerator.cpp
  RegionMap.h
  RegionMap.cpp
  RiverNetwork.h
  RiverNetwork.cpp
  LandSwell.h
  LandSwell.cpp
  LandTerrainGenerator.h
  LandTerrainGenerator.cpp
  TerrainMesher.h
  TerrainMesher.cpp
  TerrainLod.h
  TerrainLod.cpp
  TerrainSplatMap.h
  TerrainSplatMap.cpp
  TerrainMaterial.h
  TerrainMaterial.cpp
  TerrainPackage.h
  TerrainPackage.cpp
  TerrainComponent.h
  TerrainComponent.cpp)

target_link_libraries(terrain PRIVATE glm)
set_target_properties(terrain PROPERTIES POSITION_INDEPENDENT_CODE TRUE)
if(MSVC)
  set_target_properties(terrain PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS TRUE)
endif()
