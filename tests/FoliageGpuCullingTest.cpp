#include <gtest/gtest.h>

#include <filesystem>
#include <vector>

#include "FoliageCullingCheck.h"
#include "GLTestContext.h"
#include "renders/opengl/GLBuffer.h"
#include "renders/opengl/GLCapabilities.h"
#include "renders/opengl/GLFoliageCuller.h"

using namespace bird;

TEST(FoliageGpuCulling, KeepsWhatTheInstancedPathShows) {
	const GLTestContext context;
	if (!context.available()) GTEST_SKIP() << "no OpenGL context: " << context.error();
	if (!gl::GLCapabilities::current().gpuCulling ||
			!std::filesystem::exists("assets/shaders/foliage_cull.comp.bird")) {
		GTEST_SKIP() << "needs OpenGL 4.6 and baked shaders";
	}
	gl::GLFoliageCuller culler;
	checkFoliageCulling([&](std::vector<FoliageInstanceGpu> instances,
								const foliage::CullRun& run) {
		gl::GLBuffer buffer(static_cast<BufferMode>(BUFFER_STAGED | BUFFER_ARRAY),
				instances.data(), instances.size(), sizeof(FoliageInstanceGpu));
		buffer.initialize();
		culler.beginFrame();
		culler.beginView();
		const size_t index = culler.add(buffer.id(), run);
		culler.dispatch();
		return culler.readVisibleIds(index);
	});
}
