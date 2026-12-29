add_library(
  world OBJECT
  WorldGrid.h
  CellLoader.h
  StreamingSource.h
  StreamingSource.cpp
  WorldStreamer.h
  WorldStreamer.cpp
  WorldManifest.h
  WorldManifest.cpp
  TerrainSplitter.h
  TerrainSplitter.cpp
  TerrainTileSource.h
  TerrainTileSource.cpp
  TerrainCellLoader.h
  TerrainCellLoader.cpp
  GroundColorMap.h
  GroundColorMap.cpp
  TerrainHorizonMap.h
  TerrainHorizonMap.cpp
  FoliageOverrides.h
  FoliageOverrides.cpp
  FoliageCellLoader.h
  FoliageCellLoader.cpp
  ObjectCellLoader.h
  ObjectCellLoader.cpp
  WaterCellLoader.h
  WaterCellLoader.cpp
  WaterWaves.h
  WaterWaves.cpp
  StreamedWorld.h
  StreamedWorld.cpp)

target_link_libraries(world PRIVATE glm)
set_target_properties(world PROPERTIES POSITION_INDEPENDENT_CODE TRUE)
if(MSVC)
  set_target_properties(world PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS TRUE)
endif()
