add_library(
  foliage OBJECT
  FoliageTypes.h
  FoliageTypes.cpp
  FoliageMaterial.h
  FoliageMaterial.cpp
  FoliagePrototype.h
  FoliagePrototype.cpp
  FoliageLodGenerator.h
  FoliageLodGenerator.cpp
  FoliageCullBatch.h
  FoliageCullBatch.cpp
  FoliageCulling.h
  FoliageCulling.cpp
  FoliageFrame.h
  FoliageFrame.cpp
  FoliageInteractor.h
  FoliageInteractor.cpp
  FoliagePackage.h
  FoliagePackage.cpp
  RangeAllocator.h
  FoliageScatter.h
  FoliageScatter.cpp
  FoliageSystem.h
  FoliageSystem.cpp
  ImpostorAtlas.h
  ImpostorAtlas.cpp
  third_party/meshoptimizer/meshoptimizer.h
  third_party/meshoptimizer/allocator.cpp
  third_party/meshoptimizer/simplifier.cpp
  third_party/meshoptimizer/vcacheoptimizer.cpp)

target_link_libraries(foliage PRIVATE glm)
set_target_properties(foliage PROPERTIES POSITION_INDEPENDENT_CODE TRUE)
if(MSVC)
  set_target_properties(foliage PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS TRUE)
endif()
