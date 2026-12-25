#include "ShaderStages.h"

#include <cstdint>
#include <optional>
#include <stdexcept>

#include "../../platform/VFS.h"

namespace bird {

namespace {

ShaderBinary readBakedStage(const std::string& path) {
	std::optional<std::vector<uint8_t>> bytes = platform::VFS::get().readFile(path);
	if (!bytes) {
		throw ShaderBinaryError("Missing shader binary " + path + " (run BuildTools)");
	}
	try {
		return parseShaderBinary(*bytes);
	} catch (const ShaderBinaryError& error) {
		throw ShaderBinaryError(path + ": " + error.what());
	}
}

format::ShaderStageKind expectedStage(ShaderPipeline pipeline) {
	switch (pipeline) {
		case VERTEX:
			return format::SHADER_STAGE_VERTEX;
		case FRAGMENT:
			return format::SHADER_STAGE_FRAGMENT;
		case GEOMETRY:
			return format::SHADER_STAGE_GEOMETRY;
		case COMPUTE:
			return format::SHADER_STAGE_COMPUTE;
		default:
			throw std::runtime_error("Invalid shader stage.");
	}
}

}  // namespace

std::vector<ShaderBinary> loadShaderStages(
		const std::vector<std::pair<std::string, ShaderPipeline>>& stages) {
	std::vector<ShaderBinary> binaries;
	binaries.reserve(stages.size());
	for (const auto& [path, pipeline] : stages) {
		binaries.push_back(readBakedStage(path + ".bird"));
		if (binaries.back().stage != expectedStage(pipeline)) {
			throw std::runtime_error(
					path + ": baked stage does not match the requested shader stage");
		}
	}
	return binaries;
}

}  // namespace bird
