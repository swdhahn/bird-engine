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
/** Instances per workgroup, as in foliage_cull.comp. */
constexpr uint32_t kGroupSize = 64;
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
	m_runs.clear();
	m_instanceBuffers.clear();
	m_segmentCounts.clear();
	m_segments.clear();
	m_commands.clear();
	m_outputs.clear();
	m_visibleRecords = 0;
}

size_t GLFoliageCuller::add(const FoliageCullRun& run) {
	if (run.instanceBuffer == 0 || run.drawCount == 0 || run.indexCounts.empty()) {
		throw std::invalid_argument("GLFoliageCuller: a run needs a buffer, draws and meshes");
	}
	GpuRun gpu;
	std::copy(run.frustum.planes.begin(), run.frustum.planes.end(), gpu.planes.begin());
	gpu.cameraPosition = Vector4(run.cameraPosition, 0.0f);
	gpu.systemOrigin = Vector4(run.systemOrigin, 0.0f);
	gpu.lodBand = run.lodBand;
	gpu.density = run.density;
	gpu.sphere = run.sphere;
	// Relative to the view until dispatch() knows where its data lands.
	gpu.firstSegment = static_cast<uint32_t>(m_segments.size());
	gpu.firstVisible = m_visibleRecords;
	gpu.firstCommand = static_cast<uint32_t>(m_commands.size());
	gpu.commandCount = static_cast<uint32_t>(run.indexCounts.size());
	for (size_t i = 0; i < run.drawCount; i++) {
		const FoliageDraw& draw = run.draws[i];
		for (uint32_t done = 0; done < draw.instanceCount; done += kGroupSize) {
			m_segments.push_back(
					{draw.firstInstance + done, std::min(kGroupSize, draw.instanceCount - done)});
		}
		m_visibleRecords += draw.instanceCount;
	}
	for (uint32_t indices : run.indexCounts) m_commands.push_back({indices, 0, 0, 0, 0});
	m_segmentCounts.push_back(static_cast<uint32_t>(m_segments.size()) - gpu.firstSegment);
	m_instanceBuffers.push_back(run.instanceBuffer);
	m_runs.push_back(gpu);
	return m_runs.size() - 1;
}

void GLFoliageCuller::dispatch() {
	if (m_runs.empty()) return;
	PROFILE_SCOPE("FoliageGpuCull");
	Frame& frame = m_frames[m_frame];
	const uint32_t firstSegment =
			append(frame.segments, m_segments.data(), m_segments.size() * sizeof(Segment)) /
			static_cast<uint32_t>(sizeof(Segment));
	const uint32_t firstCommand =
			append(frame.commands, m_commands.data(), m_commands.size() * sizeof(IndirectDrawCommand)) /
			static_cast<uint32_t>(sizeof(IndirectDrawCommand));
	const uint32_t firstVisible =
			append(frame.visible, nullptr, size_t{m_visibleRecords} * sizeof(FoliageInstanceGpu)) /
			static_cast<uint32_t>(sizeof(FoliageInstanceGpu));
	for (GpuRun& run : m_runs) {
		run.firstSegment += firstSegment;
		run.firstCommand += firstCommand;
		run.firstVisible += firstVisible;
		m_outputs.push_back({run.firstVisible, run.firstCommand});
	}
	const uint32_t firstRun = append(frame.runs, m_runs.data(), m_runs.size() * sizeof(GpuRun)) /
							  static_cast<uint32_t>(sizeof(GpuRun));

	m_program->bind();
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, frame.segments.id);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, frame.runs.id);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, frame.commands.id);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, frame.visible.id);
	for (uint32_t i = 0; i < m_runs.size(); i++) {
		glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, m_instanceBuffers[i]);
		// The guaranteed group limit is 65535: over four million instances.
		const uint32_t runIndex = firstRun + i;
		m_program->setPushConstants(&runIndex, sizeof(runIndex));
		glDispatchCompute(m_segmentCounts[i], 1, 1);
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
size_t GLFoliageCuller::add(const FoliageCullRun&) {
	return 0;
}
void GLFoliageCuller::dispatch() {}
std::vector<uint32_t> GLFoliageCuller::readVisibleIds(size_t) const {
	return {};
}

#endif

}  // namespace bird::gl
