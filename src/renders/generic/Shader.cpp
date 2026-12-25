//
// Created by Seth Hahn on 12/3/22.
//

#include "Shader.h"

#include <stdexcept>

#include "GraphicsBackend.h"

namespace bird {

std::string ShaderBuilder::cacheKey() const {
	std::string key;
	for (const auto& stage : m_shaderFiles) {
		key += stage.first + "|";
	}
	return key;
}

std::shared_ptr<Shader> ShaderBuilder::build() const {
	if (m_shaderFiles.empty()) {
		throw std::logic_error("ShaderBuilder: no shader stage attached.");
	}
	return activeGraphicsBackend().createShader(m_shaderFiles);
}

ShaderBuilder& ShaderBuilder::attachShaderFile(
	std::string fileName, const ShaderPipeline shaderStage) {
	m_shaderFiles.push_back(
		std::pair<std::string, ShaderPipeline>(fileName, shaderStage));
	return *this;
}

Shader::Shader() {}

Shader::~Shader() {}

void Shader::write() {}

void Shader::read() {}

void Shader::swapFrom(Shader& other) {
	std::swap(m_pipeline, other.m_pipeline);
	std::swap(m_textureCount, other.m_textureCount);
	std::swap(m_variableNames, other.m_variableNames);
}

}  // namespace bird
