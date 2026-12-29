cmake_minimum_required(VERSION 3.5)

project(GenerateLibraries)
set(CMAKE_CXX_STANDARD 17)

cmake_policy(SET CMP0135 NEW)

include(ExternalProject)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(DEPS_INSTALL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/install")

# Every dependency builds with one build type. Left unset, projects such as
# Assimp, shaderc and SPIRV-Cross default to Debug, and MSVC cannot link a
# Debug runtime (/MDd, _ITERATOR_DEBUG_LEVEL=2) into a Release engine.
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type for every dependency" FORCE)
endif()
set(BIRD_DEP_BUILD_ARGS "-DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}")


if(MSVC)
	# Visual Studio / MSVC specific
	set(LIB_EXT ".lib")
	set(LIB_PREFIX "")      # MSVC often outputs "volk.lib"
	# Only multi-config generators (Visual Studio) nest output under a
	# per-config subfolder (Debug/Release/...); single-config generators
	# used with cl.exe (e.g. Ninja) do not, even though MSVC is still TRUE.
	get_property(IS_MULTI_CONFIG_GENERATOR GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
	if(IS_MULTI_CONFIG_GENERATOR)
		set(BUILD_SUBDIR "/$<CONFIG>")
	else()
		set(BUILD_SUBDIR "")
	endif()
	set(COMPILER_WARNING_FLAGS "") # Clear GCC flags for MSVC
	message(STATUS "Configuring for MSVC (Windows)")
else()
	# Linux / Mac / Unix / MinGW
	set(LIB_EXT ".a")
	set(LIB_PREFIX "lib")
	set(BUILD_SUBDIR "")
	set(COMPILER_WARNING_FLAGS "-DCMAKE_CXX_FLAGS=-Wno-error -Wdeprecated-declarations")
endif()

# ==============================================================================
# DART SDK (Pre-compiled Download)
# ==============================================================================
# Detect OS
if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
	set(DART_OS "windows")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
	set(DART_OS "macos")
else()
	set(DART_OS "linux")
endif()

# Detect Architecture
if(CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64|arm64")
	set(DART_ARCH "arm64")
else()
	set(DART_ARCH "x64")
endif()

set(DART_SDK_VERSION "3.8.2")
set(DART_SDK_URL "https://storage.googleapis.com/dart-archive/channels/stable/release/${DART_SDK_VERSION}/sdk/dartsdk-${DART_OS}-${DART_ARCH}-release.zip")

ExternalProject_Add(
		DART_SDK
		URL ${DART_SDK_URL}
		PREFIX ${CMAKE_CURRENT_SOURCE_DIR}/DART_SDK
		# No build or configure steps required for pre-compiled binaries
		CONFIGURE_COMMAND ""
		BUILD_COMMAND ""
		# Copy the extracted dart-sdk folder to our install directory
		INSTALL_COMMAND ${CMAKE_COMMAND} -E copy_directory <SOURCE_DIR> ${DEPS_INSTALL_DIR}/dart-sdk
)

# ==============================================================================
# DART SHARED LIBRARY (Embedded Dart VM matching Dart 3.8.2)
# ==============================================================================
if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
	set(DART_DLL_PLATFORM "win")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
	set(DART_DLL_PLATFORM "macos")
else()
	set(DART_DLL_PLATFORM "linux")
endif()

set(DART_SHARED_LIB_VERSION "0.2.0")
set(DART_SHARED_LIB_URL "https://github.com/fuzzybinary/dart_shared_library/releases/download/${DART_SHARED_LIB_VERSION}/lib-${DART_DLL_PLATFORM}.zip")

ExternalProject_Add(
		DART_SHARED_LIB
		URL ${DART_SHARED_LIB_URL}
		PREFIX ${CMAKE_CURRENT_SOURCE_DIR}/DART_SHARED_LIB
		CONFIGURE_COMMAND ""
		BUILD_COMMAND ""
		INSTALL_COMMAND ${CMAKE_COMMAND} -E copy_directory <SOURCE_DIR> ${DEPS_INSTALL_DIR}/dart_shared_library
)

# ==============================================================================
# C++ DEPENDENCIES
# ==============================================================================

ExternalProject_Add(
		GLM
		URL "https://github.com/g-truc/glm/archive/refs/tags/0.9.9.8.tar.gz"
		PREFIX ${CMAKE_CURRENT_SOURCE_DIR}/GLM
		BUILD_COMMAND ""
		CONFIGURE_COMMAND ""
		CMAKE_ARGS ${BIRD_DEP_BUILD_ARGS} -DCMAKE_POLICY_VERSION_MINIMUM=3.5
		INSTALL_COMMAND ${CMAKE_COMMAND} -E copy_directory <SOURCE_DIR>/glm
																		${DEPS_INSTALL_DIR}/include/glm)

set(GLFW_APPLE_FLAG "")
if(APPLE)
	set(GLFW_APPLE_FLAG "-DCMAKE_C_FLAGS=-fblocks")
endif()
ExternalProject_Add(
		GLFW
		URL "https://github.com/glfw/glfw/archive/refs/tags/3.3.8.tar.gz"
		PREFIX ${CMAKE_CURRENT_SOURCE_DIR}/GLFW
		CMAKE_ARGS ${BIRD_DEP_BUILD_ARGS} -DGLFW_BUILD_EXAMPLES=OFF -DGLFW_BUILD_DOCS=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5
													-DGLFW_BUILD_TESTS=OFF ${GLFW_APPLE_FLAG}
													"-DCMAKE_INSTALL_PREFIX=${DEPS_INSTALL_DIR}")

ExternalProject_Add(
		GLEW
		URL "https://github.com/Perlmint/glew-cmake/archive/refs/tags/glew-cmake-2.2.0.tar.gz"
		PREFIX ${CMAKE_CURRENT_SOURCE_DIR}/GLEW
		CMAKE_ARGS ${BIRD_DEP_BUILD_ARGS} -DONLY_LIBS=ON -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -Dglew-cmake_BUILD_SHARED=OFF "-DCMAKE_INSTALL_PREFIX=${DEPS_INSTALL_DIR}")

# Assimp bundles an old zlib snapshot (contrib/zlib). Its zutil.h legacy
# fallback code #defines fdopen() to NULL, which collides with the real
# fdopen() declaration in the macOS SDK's <stdio.h> under the newer
# clang/SDK that ships for Apple Silicon, breaking the build. On M-series
# Macs and beyond, use the system zlib instead; everyone else keeps
# building it from source as before.
set(ASSIMP_ZLIB_FLAG "-DASSIMP_BUILD_ZLIB=ON")
if(APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "arm64")
	set(ASSIMP_ZLIB_FLAG "-DASSIMP_BUILD_ZLIB=OFF")
endif()

ExternalProject_Add(
		ASSIMP
		URL "https://github.com/assimp/assimp/archive/refs/tags/v6.0.6.tar.gz"
		PREFIX ${CMAKE_CURRENT_SOURCE_DIR}/ASSIMP
		PATCH_COMMAND ${CMAKE_COMMAND} -DASSIMP_SOURCE_DIR=<SOURCE_DIR>
									-P ${CMAKE_CURRENT_SOURCE_DIR}/patches/assimp-fbx.cmake
		CMAKE_ARGS ${BIRD_DEP_BUILD_ARGS} -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DASSIMP_BUILD_TESTS=OFF
													-DBUILD_SHARED_LIBS=OFF
													${ASSIMP_ZLIB_FLAG}
													-DASSIMP_WARNINGS_AS_ERRORS=OFF
													-DASSIMP_INSTALL_PDB=OFF
													"-DCMAKE_INSTALL_PREFIX=${DEPS_INSTALL_DIR}"
													${COMPILER_WARNING_FLAGS})

ExternalProject_Add(
								VULKAN
								URL "https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v1.3.266.tar.gz"
								PREFIX ${CMAKE_CURRENT_SOURCE_DIR}/VULKAN
								BUILD_COMMAND ""
								CONFIGURE_COMMAND ""
								INSTALL_COMMAND
								${CMAKE_COMMAND} -E copy_directory <SOURCE_DIR>/include
								${DEPS_INSTALL_DIR}/include)

ExternalProject_Add(
		VOLK
		URL "https://github.com/zeux/volk/archive/refs/tags/vulkan-sdk-1.3.268.0.tar.gz"
		PREFIX ${CMAKE_CURRENT_SOURCE_DIR}/VOLK
		CMAKE_ARGS ${BIRD_DEP_BUILD_ARGS} "-DCMAKE_INSTALL_PREFIX=${DEPS_INSTALL_DIR}" -DVOLK_INSTALL=ON -DCMAKE_POLICY_VERSION_MINIMUM=3.5 "-DCMAKE_C_FLAGS=-I${DEPS_INSTALL_DIR}/include"
		DEPENDS VULKAN
		INSTALL_COMMAND
				${CMAKE_COMMAND} -E copy <BINARY_DIR>${BUILD_SUBDIR}/${LIB_PREFIX}volk${LIB_EXT}
				${DEPS_INSTALL_DIR}/lib/${LIB_PREFIX}volk${LIB_EXT}
		COMMAND ${CMAKE_COMMAND} -E copy <SOURCE_DIR>/volk.h
										${DEPS_INSTALL_DIR}/include/volk.h)

# Device memory for the Vulkan backend; a single header.
ExternalProject_Add(
		VMA
		URL "https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/archive/refs/tags/v3.1.0.tar.gz"
		PREFIX ${CMAKE_CURRENT_SOURCE_DIR}/VMA
		BUILD_COMMAND ""
		CONFIGURE_COMMAND ""
		INSTALL_COMMAND ${CMAKE_COMMAND} -E copy <SOURCE_DIR>/include/vk_mem_alloc.h
										${DEPS_INSTALL_DIR}/include/vk_mem_alloc.h)

ExternalProject_Add(
		SPIRV_CROSS
		URL "https://github.com/KhronosGroup/SPIRV-Cross/archive/refs/tags/MoltenVK-1.1.5.tar.gz"
		PREFIX ${CMAKE_CURRENT_SOURCE_DIR}/SPIRV_CROSS
		CMAKE_ARGS ${BIRD_DEP_BUILD_ARGS} "-DCMAKE_INSTALL_PREFIX=${DEPS_INSTALL_DIR}" -DCMAKE_POLICY_VERSION_MINIMUM=3.5
													-DSPIRV_CROSS_ENABLE_TESTS=OFF -DSPIRV_CROSS_CLI=OFF)

# --- Shaderc Setup ---
set(SHADERC_EXTRA_ARGS "")
if(MSVC)
	# Ensure Shaderc links against the Dynamic Runtime DLL
	set(SHADERC_EXTRA_ARGS "-DSHADERC_ENABLE_SHARED_CRT=ON")
endif()
ExternalProject_Add(
		SHADERC
		URL "https://github.com/google/shaderc/archive/refs/tags/v2025.4.tar.gz"
		PREFIX ${CMAKE_CURRENT_SOURCE_DIR}/SHADERC
		CMAKE_ARGS ${BIRD_DEP_BUILD_ARGS} "-DCMAKE_INSTALL_PREFIX=${DEPS_INSTALL_DIR}" -DCMAKE_POLICY_VERSION_MINIMUM=3.5
													-DSHADERC_SKIP_TESTS=TRUE
													-DSHADERC_SKIP_EXAMPLES=TRUE
													-DSHADERC_SKIP_COPYRIGHT_CHECK=TRUE
													-DSHADERC_ENABLE_GLSLANG_COMBINED=ON
													-DSHADERC_ENABLE_SPIRV_TOOLS_COMBINED=ON
													-DZLIB_USE_STATIC_LIBS=OFF
													${SHADERC_EXTRA_ARGS})

ExternalProject_Add_Step(
		SHADERC git-deps
		DEPENDERS configure
		DEPENDEES patch
		WORKING_DIRECTORY <SOURCE_DIR>
		COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/SHADERC/src/SHADERC/utils/git-sync-deps
		COMMENT "Downloading Dependencies")

# --- Jolt Setup ---
set(JOLT_EXTRA_ARGS "")
if(MSVC)
	# Force Jolt to use /MD (Dynamic) to match your main project
	# Jolt's own ENABLE_ALL_WARNINGS default (ON) adds /Wall /WX, which
	# treats warnings MSVC emits inside the Windows SDK's own headers
	# (e.g. wingdi.h) as hard errors; disable it rather than patching SDK code.
	set(JOLT_EXTRA_ARGS "-DUSE_STATIC_MSVC_RUNTIME_LIBRARY=OFF" "-DENABLE_ALL_WARNINGS=OFF")
endif()
ExternalProject_Add(
		JOLT
		URL "https://github.com/jrouwe/JoltPhysics/archive/refs/tags/v5.4.0.tar.gz"
		PREFIX ${CMAKE_CURRENT_SOURCE_DIR}/JOLT
		SOURCE_SUBDIR Build
		# DOUBLE_PRECISION: world positions are 64-bit, for worlds of any size.
		CMAKE_ARGS ${BIRD_DEP_BUILD_ARGS} -DDOUBLE_PRECISION=ON -DCROSS_PLATFORM_DETERMINISTIC=ON -DTARGET_UNIT_TESTS=OFF -DTARGET_HELLO_WORLD=OFF -DTARGET_PERFORMANCE_TEST=OFF -DTARGET_SAMPLES=OFF -DTARGET_VIEWER=OFF ${JOLT_EXTRA_ARGS} -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_POLICY_VERSION_MINIMUM=3.5
													# Release: matches the JPH_* definitions Jolt exports to Debug and
													# Release consumers (profiler, debug renderer), so layouts agree.
													-DCMAKE_BUILD_TYPE=Release
													# RTTI: engine classes derive from Jolt interfaces (debug renderer)
													# and use dynamic_cast, so typeinfo must exist in the library.
													-DCPP_RTTI_ENABLED=ON
													"-DCMAKE_INSTALL_PREFIX=${DEPS_INSTALL_DIR}")

# --- Recast & Detour Setup ---
ExternalProject_Add(
		RECASTNAVIGATION
		URL "https://github.com/recastnavigation/recastnavigation/archive/refs/tags/v1.6.0.tar.gz"
		PREFIX ${CMAKE_CURRENT_SOURCE_DIR}/RECASTNAVIGATION
		CMAKE_ARGS ${BIRD_DEP_BUILD_ARGS}
													-DRECASTNAVIGATION_DEMO=OFF
													-DRECASTNAVIGATION_TESTS=OFF
													-DRECASTNAVIGATION_EXAMPLES=OFF
													-DBUILD_SHARED_LIBS=OFF
													-DCMAKE_POSITION_INDEPENDENT_CODE=ON
													-DCMAKE_POLICY_VERSION_MINIMUM=3.5
													"-DCMAKE_INSTALL_PREFIX=${DEPS_INSTALL_DIR}")




if(APPLE)
	# 1. Identify the target name (Standard GLEW uses 'libglew_static' or 'glew_s')
	set(TARGET_TO_FIX "libglew_static")

	# 2. Check if target exists (safety check)
	if(TARGET ${TARGET_TO_FIX})
		# 3. Get the current list of interface libraries
		get_target_property(CURRENT_LIBS ${TARGET_TO_FIX} INTERFACE_LINK_LIBRARIES)

		if(CURRENT_LIBS)
			# 4. Remove AGL framework from the list
			list(FILTER CURRENT_LIBS EXCLUDE REGEX "AGL\\.framework")

			# 5. Write the cleaned list back to the target
			set_target_properties(${TARGET_TO_FIX} PROPERTIES
																				INTERFACE_LINK_LIBRARIES "${CURRENT_LIBS}"
												)
			message(STATUS "Fixed GLEW: Removed deprecated AGL dependency from ${TARGET_TO_FIX}")
		endif()
	endif()
endif()
