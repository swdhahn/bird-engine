add_library(
  renders OBJECT
  GraphicsPipeline.cpp
  GraphicsPipeline.h
  GraphicsBackends.cpp
  Window.cpp
  Window.h
  GraphicsConstants.h
  generic/Texture.cpp
  generic/Texture.h
  generic/Font.cpp
  generic/Font.h
  generic/ShaderBinary.cpp
  generic/ShaderBinary.h
  generic/Buffer.h
  generic/RawBuffer.h
  generic/HostRawBuffer.h
  generic/GraphicsBackend.cpp
  generic/GraphicsBackend.h
  generic/HostBackend.cpp
  generic/HostBackend.h
  generic/FrameCapture.cpp
  generic/FrameCapture.h
  generic/ShaderStages.cpp
  generic/ShaderStages.h
  generic/PixelFormats.cpp
  generic/PixelFormats.h
  generic/HostMesh.h
  generic/HostTexture.h
  generic/FrameStats.h
  generic/FrameStats.cpp
  generic/RawBuffer.cpp
  generic/Mesh.cpp
  generic/Mesh.h
  generic/Material.cpp
  generic/Material.h
  generic/ShaderMaterial.cpp
  generic/ShaderMaterial.h
  generic/Shader.cpp
  generic/Shader.h
  generic/FrameBuffer.h
  generic/FrameBuffer.cpp
  generic/Bounds.h
  generic/EnvironmentImage.h
  generic/EnvironmentImage.cpp
  generic/EnvironmentMap.h
  generic/EnvironmentMap.cpp
  generic/FrustumCuller.h
  generic/FrustumCuller.cpp
  generic/GpuLayouts.h
  generic/RenderQueue.h
  generic/DrawBatches.h
  generic/DrawBatches.cpp
  generic/RenderQueue.cpp
  generic/FogFrame.h
  generic/FogFrame.cpp
  generic/Fog.h
  generic/Fog.cpp
  generic/LightList.h
  generic/LightList.cpp
  generic/ShadowAtlas.h
  generic/ShadowAtlas.cpp
  generic/ShadowMath.h
  generic/ShadowMath.cpp
  generic/ShadowPlanner.h
  generic/ShadowPlanner.cpp
  generic/PrimitiveMeshes.h
  generic/PrimitiveMeshes.cpp
  generic/MeshArrays.cpp
  generic/MeshArrays.h)

add_subdirectory(opengl)
if(BIRD_RENDERER_VULKAN)
  add_subdirectory(vulkan)
  target_compile_definitions(renders PRIVATE BIRD_RENDERER_VULKAN)
endif()
if(BIRD_ENABLE_METAL)
  add_subdirectory(metal)
endif()

target_link_libraries(opengl-renderer PRIVATE glm ${BIRD_GL_LIBRARIES})
target_link_libraries(
  renders
  PRIVATE 
      glm ${BIRD_GL_LIBRARIES} opengl-renderer
)

target_include_directories(renders PRIVATE opengl)
set_target_properties(renders PROPERTIES POSITION_INDEPENDENT_CODE TRUE)

if(MSVC)
    set_target_properties(renders PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS TRUE)
endif()
