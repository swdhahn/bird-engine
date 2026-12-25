#ifndef BIRD_SHADER_STAGES_H
#define BIRD_SHADER_STAGES_H

#include <string>
#include <utility>
#include <vector>

#include "Shader.h"
#include "ShaderBinary.h"

namespace bird {

/**
 * Loads the baked file (<path>.bird) of every stage through the platform
 * VFS, so shaders inside an APK or app bundle load like files on a desktop.
 * @throws ShaderBinaryError when a file is missing or invalid.
 * @throws std::runtime_error when a file holds another stage than asked for.
 */
std::vector<ShaderBinary> loadShaderStages(
		const std::vector<std::pair<std::string, ShaderPipeline>>& stages);

}  // namespace bird

#endif	// BIRD_SHADER_STAGES_H
