#include <gtest/gtest.h>

#import <Metal/Metal.h>

#include <filesystem>
#include <string>
#include <vector>

#include "renders/generic/ShaderBinary.h"

using bird::ShaderBinary;
namespace format = bird::format;

namespace {

std::vector<std::string> bakedShaders() {
	std::vector<std::string> paths;
	for (const auto& entry :
			std::filesystem::directory_iterator(BIRD_SOURCE_DIR "/assets/shaders")) {
		if (entry.path().extension() == ".bird") paths.push_back(entry.path().string());
	}
	return paths;
}

}  // namespace

/** SPIRV-Cross output is only proven by the compiler of the machine that runs it. */
TEST(MLShaderCompile, EveryBakedStageCompiles) {
	@autoreleasepool {
		id<MTLDevice> device = MTLCreateSystemDefaultDevice();
		if (device == nil) GTEST_SKIP() << "no Metal device";
		const std::vector<std::string> paths = bakedShaders();
		ASSERT_FALSE(paths.empty());
		// One slot per shader: the blocks below run at the same time.
		std::vector<std::string> errors(paths.size());
		std::string* results = errors.data();
		const std::string* names = paths.data();
		dispatch_apply(paths.size(), DISPATCH_APPLY_AUTO, ^(size_t i) {
			@autoreleasepool {
				const ShaderBinary binary = bird::readShaderBinaryFile(names[i]);
				const std::string text = binary.variantText(format::SHADER_TARGET_MSL);
				NSError* error = nil;
				id<MTLLibrary> library = [device newLibraryWithSource:@(text.c_str())
															  options:nil
																error:&error];
				if (library == nil) {
					results[i] = error.localizedDescription.UTF8String;
				} else if ([library newFunctionWithName:@"main0"] == nil) {
					results[i] = "no function main0";
				}
			}
		});
		for (size_t i = 0; i < paths.size(); i++) {
			EXPECT_TRUE(errors[i].empty()) << paths[i] << ":\n" << errors[i];
		}
	}
}
