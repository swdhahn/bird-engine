add_executable(Bird_unit_tests
  UIGeometryTest.cpp UITextTest.cpp UILayoutTest.cpp UIInputTest.cpp
  UITextEditTest.cpp UIWidgetTest.cpp UIDrawListTest.cpp UIPopupTest.cpp
  UIInputsV2Test.cpp UITextAreaTest.cpp UIMenuTest.cpp UIListTreeTest.cpp
  UIColorTest.cpp UIRichInputsTest.cpp PhysicsTest.cpp NavigationTest.cpp
  MaterialTest.cpp RenderQueueTest.cpp FrustumCullingTest.cpp IBLTest.cpp ParticleEmitterTest.cpp ShadowTest.cpp ResourceConventionTest.cpp
  GLCapabilitiesTest.cpp PlatformTest.cpp ResourceManagerTest.cpp
  AnimationCoreTest.cpp UIAnimationTest.cpp SkeletalAnimationTest.cpp
  SerializationTest.cpp
  EventBusTest.cpp
  NetworkFoundationTest.cpp
  NetworkCryptoTest.cpp
  NetworkConnectionTest.cpp
  NetworkSessionTest.cpp
  NetworkSystemTest.cpp
  NetworkReplicationTest.cpp
  NetworkPredictionTest.cpp VehicleTest.cpp NetworkVehicleTest.cpp
  NetworkCallTest.cpp
  NetworkValueTest.cpp
  NetworkRecordingTest.cpp
  NetworkLevelTest.cpp
  NetworkAnimationTest.cpp
  NetworkDiscoveryTest.cpp
  NetworkIdentityTest.cpp
  NetworkHostileTest.cpp NetworkEnduranceTest.cpp
  ServerConsoleTest.cpp
  HeadlessApplicationTest.cpp
  LaunchOptionsTest.cpp
  PasswordTest.cpp
  DiagnosticsTest.cpp
  AudioTest.cpp
  AdvancedAnimationTest.cpp
  LevelEditorTest.cpp
  LifetimeTest.cpp
  CameraTest.cpp
  TextUtf8Test.cpp
  VisibilityAndStatsTest.cpp
  TerrainTest.cpp
  TerrainHorizonTest.cpp
  MeshArraysTest.cpp
  JointAccessTest.cpp
  ProceduralSkinningTest.cpp
  SpatialPartitionTest.cpp
  FoliageTest.cpp
  LargeWorldTest.cpp
  JobSystemTest.cpp
  WorldStreamingTest.cpp
  StreamedWorldTest.cpp
  InfiniteWorldTest.cpp
  LandTerrainTest.cpp
  RenderScaleTest.cpp DrawBatchesTest.cpp
  FogTest.cpp FoliageFrameTest.cpp
)
target_include_directories(Bird_unit_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(NOT BIRD_GL_PROFILE STREQUAL "ES")
  # These open a window: skipped where no suitable OpenGL context exists.
  set(BIRD_RENDERER_TESTS
    FoliageCullingCheck.cpp FoliageGpuCullingTest.cpp InfiniteWorldOnScreenTest.cpp
    FogTestRenderer.cpp GLFogTestRenderer.cpp FogOnScreenTest.cpp)
  find_package(OpenGL REQUIRED)  # the fog tests read pixels back
  target_link_libraries(Bird_unit_tests PRIVATE OpenGL::GL)
  if(BIRD_RENDERER_VULKAN)
    # Skipped where no Vulkan 1.2 device exists, except VKCoreTest.
    list(APPEND BIRD_RENDERER_TESTS VKCoreTest.cpp VKFogTestRenderer.cpp VKRendererTest.cpp)
    target_compile_definitions(Bird_unit_tests PRIVATE BIRD_TEST_VULKAN)
    # Headers only: the functions volk loaded are those of Bird_core.
    target_include_directories(Bird_unit_tests SYSTEM PRIVATE
      $<TARGET_PROPERTY:VOLK::volk,INTERFACE_INCLUDE_DIRECTORIES>)
  endif()
  target_sources(Bird_unit_tests PRIVATE ${BIRD_RENDERER_TESTS})
  set_source_files_properties(${BIRD_RENDERER_TESTS} PROPERTIES
    COMPILE_DEFINITIONS BIRD_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
endif()
if(BIRD_ENABLE_METAL)
  # Skipped where no Metal device exists.
  set(BIRD_METAL_TESTS
    MLShaderCompileTest.mm MLFrameArenaTest.mm MLFormatsTest.mm MLFoliageCullingTest.mm)
  target_sources(Bird_unit_tests PRIVATE ${BIRD_METAL_TESTS})
  set_source_files_properties(${BIRD_METAL_TESTS} PROPERTIES
    COMPILE_OPTIONS -fobjc-arc
    COMPILE_DEFINITIONS BIRD_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
endif()
target_link_libraries(Bird_unit_tests PRIVATE Bird_core GTest::gtest_main)
if(BIRD_ENABLE_HOT_RELOAD)
  target_sources(Bird_unit_tests PRIVATE HotReloadTest.cpp)
endif()

include(GoogleTest)
gtest_discover_tests(Bird_unit_tests)

# Bake tests link the BuildTools library only; no engine runtime or GL.
# The import test also plays the baked clip, so it compiles the runtime
# pieces it needs instead of linking the whole engine.
add_executable(Bird_bake_tests ShaderBakeTest.cpp SkeletalImportTest.cpp ModelBakeTest.cpp
  ${CMAKE_SOURCE_DIR}/src/animation/PlaybackClock.cpp
  ${CMAKE_SOURCE_DIR}/src/animation/skeletal/AnimationParameters.cpp
  ${CMAKE_SOURCE_DIR}/src/animation/skeletal/BoneMask.cpp
  ${CMAKE_SOURCE_DIR}/src/animation/skeletal/PoseOps.cpp
  ${CMAKE_SOURCE_DIR}/src/animation/skeletal/PoseNode.cpp
  ${CMAKE_SOURCE_DIR}/src/animation/skeletal/BlendTree.cpp
  ${CMAKE_SOURCE_DIR}/src/animation/skeletal/AnimationStateMachine.cpp
  ${CMAKE_SOURCE_DIR}/src/animation/skeletal/TwoBoneIK.cpp
  ${CMAKE_SOURCE_DIR}/src/animation/skeletal/RootMotion.cpp
  ${CMAKE_SOURCE_DIR}/src/animation/skeletal/SkeletalDebugDraw.cpp
  ${CMAKE_SOURCE_DIR}/src/animation/skeletal/SkeletalAnimator.cpp)
target_link_libraries(Bird_bake_tests PRIVATE BirdBake GTest::gtest_main)
target_compile_definitions(Bird_bake_tests PRIVATE
  BIRD_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
gtest_discover_tests(Bird_bake_tests)

if(BIRD_ENABLE_DART)
  add_executable(Bird_dart_tests DartIntegrationTest.cpp DartNetworkTest.cpp)
  target_include_directories(Bird_dart_tests PRIVATE ${CMAKE_SOURCE_DIR}/src)
  target_compile_definitions(Bird_dart_tests PRIVATE
    BIRD_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  target_link_libraries(Bird_dart_tests PRIVATE Bird_core GTest::gtest_main)
  if(UNIX AND NOT APPLE)
    target_link_options(Bird_dart_tests PRIVATE -Wl,--export-dynamic)
  endif()
  set_target_properties(Bird_dart_tests PROPERTIES
    BUILD_WITH_INSTALL_RPATH TRUE
    INSTALL_RPATH "$<IF:$<PLATFORM_ID:Darwin>,@loader_path,$ORIGIN>"
  )
  if(BIRD_DART_EXE AND CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
    target_sources(Bird_dart_tests PRIVATE DartCompiledGameTest.cpp)
    target_compile_definitions(Bird_dart_tests PRIVATE
      BIRD_DART_EXE="${BIRD_DART_EXE}"
      BIRD_LIBRARY_DIR="$<TARGET_FILE_DIR:Bird_core>")
  endif()
  gtest_discover_tests(Bird_dart_tests)
endif()
