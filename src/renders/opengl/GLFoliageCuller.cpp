#include "GLFoliageCuller.h"

#include <algorithm>
#include <stdexcept>

#include "../../diagnostics/Profiler.h"
#include "GLApi.h"
#include "GLCapabilities.h"
#include "GLShader.h"

namespace bird::gl {

#ifndef BIRD_GL_ES

namespace {

constexpr const char* kCullShader = "assets/shaders/foliage_cull.comp";
constexpr uint32_t kMinimumStreamBytes = 64 * 1024;

}  // namespace

GLFoliageCuller::GLFoliageCuller() {
	if (!GLCapabilities::current().gpuCulling) {
		throw std::runtime_error("GLFoliageCuller: this context has no compute culling");
	}
	m_program = std::make_unique<GLShader>(
			std::vector<std::pair<std::string, ShaderPipeline>>{{kCullShader, COMPUTE}});
}

GLFoliageCuller::~GLFoliageCuller() {
	for (Frame& frame : m_frames) {
		for (Stream* stream : {&frame.segments, &frame.runs, &frame.commands, &frame.visible}) {
			if (stream->id != 0) glDeleteBuffers(1, &stream->id);
		}
	}
}

uint32_t GLFoliageCuller::append(Stream& stream, const void* data, size_t bytes) {
	if (stream.used + bytes > stream.capacity) {
		// Draws already issued keep the old storage alive until they finish.
		if (stream.id != 0) glDeleteBuffers(1, &stream.id);
		stream.capacity =
				std::max({static_cast<uint32_t>(bytes), 2 * stream.capacity, kMinimumStreamBytes});
		stream.used = 0;
		glGenBuffers(1, &stream.id);
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, stream.id);
		glBufferData(GL_SHADER_STORAGE_BUFFER, stream.capacity, nullptr, GL_DYNAMIC_DRAW);
	}
	const uint32_t offset = stream.used;
	if (data != nullptr) {
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, stream.id);
		glBufferSubData(GL_SHADER_STORAGE_BUFFER, offset, static_cast<GLsizeiptr>(bytes), data);
	}
	stream.used += static_cast<uint32_t>(bytes);
	return offset;
}

void GLFoliageCuller::beginFrame() {
	m_frame = (m_frame + 1) % kFramesInFlight;
	Frame& frame = m_frames[m_frame];
	for (Stream* stream : {&frame.segments, &frame.runs, &frame.commands, &frame.visible}) {
		stream->used = 0;
	}
}

void GLFoliageCuller::beginView() {
	m_batch.clear();
	m_instanceBuffers.clear();
	m_outputs.clear();
}

size_t GLFoliageCuller::add(uint32_t instanceBuffer, const foliage::CullRun& run) {
	if (instanceBuffer == 0) {
		throw std::invalid_argument("GLFoliageCuller: a run needs a buffer");
	}
	const size_t index = m_batch.add(run);
	m_instanceBuffers.push_back(instanceBuffer);
	return index;
}

void GLFoliageCuller::dispatch() {
	if (m_batch.runs().empty()) return;
	PROFILE_SCOPE("FoliageGpuCull");
	Frame& frame = m_frames[m_frame];
	const auto appendAll = [](Stream& stream, const auto& elements) {
		const size_t stride = sizeof(elements[0]);
		return append(stream, elements.data(), elements.size() * stride) /
			   static_cast<uint32_t>(stride);
	};
	const uint32_t firstSegment = appendAll(frame.segments, m_batch.segments());
	const uint32_t firstCommand = appendAll(frame.commands, m_batch.commands());
	const uint32_t firstVisible =
			append(frame.visible, nullptr,
					size_t{m_batch.visibleCapacity()} * sizeof(FoliageInstanceGpu)) /
			static_cast<uint32_t>(sizeof(FoliageInstanceGpu));
	m_batch.place(firstSegment, firstVisible, firstCommand);
	for (const foliage::GpuCullRun& run : m_batch.runs()) {
		m_outputs.push_back({run.firstVisible, run.firstCommand});
	}
	const uint32_t firstRun = appendAll(frame.runs, m_batch.runs());

	m_program->bind();
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, frame.segments.id);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, frame.runs.id);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, frame.commands.id);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, frame.visible.id);
	for (uint32_t i = 0; i < m_batch.runs().size(); i++) {
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_instanceBuffers[i]);
		// The guaranteed group limit is 65535: over four million instances.
		const uint32_t runIndex = firstRun + i;
		m_program->setPushConstants(&runIndex, sizeof(runIndex));
		glDispatchCompute(m_batch.groupCount(i), 1, 1);
	}
	glMemoryBarrier(GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT | GL_COMMAND_BARRIER_BIT);
}

std::vector<uint32_t> GLFoliageCuller::readVisibleIds(size_t run) const {
	const Output& result = output(run);
	const Frame& frame = m_frames[m_frame];
	glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
	IndirectDrawCommand command;
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, frame.commands.id);
	glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
			static_cast<GLintptr>(result.firstCommand) * sizeof(IndirectDrawCommand), sizeof(IndirectDrawCommand),
			&command);
	std::vector<FoliageInstanceGpu> records(command.instanceCount);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, frame.visible.id);
	glGetBufferSubData(GL_SHADER_STORAGE_BUFFER,
			static_cast<GLintptr>(result.firstVisible) * sizeof(FoliageInstanceGpu),
			static_cast<GLsizeiptr>(records.size() * sizeof(FoliageInstanceGpu)), records.data());
	std::vector<uint32_t> ids;
	ids.reserve(records.size());
	for (const FoliageInstanceGpu& record : records) ids.push_back(record.id);
	return ids;
}

#else  // OpenGL ES 3.0 and WebGL 2 have no compute shaders.

GLFoliageCuller::GLFoliageCuller() {
	throw std::runtime_error("GLFoliageCuller: OpenGL ES has no compute culling");
}
GLFoliageCuller::~GLFoliageCuller() = default;
uint32_t GLFoliageCuller::append(Stream&, const void*, size_t) {
	return 0;
}
void GLFoliageCuller::beginFrame() {}
void GLFoliageCuller::beginView() {}
size_t GLFoliageCuller::add(uint32_t, const foliage::CullRun&) {
	return 0;
}
void GLFoliageCuller::dispatch() {}
std::vector<uint32_t> GLFoliageCuller::readVisibleIds(size_t) const {
	return {};
}

#endif

}  // namespace bird::gl
