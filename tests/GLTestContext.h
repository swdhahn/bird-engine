#ifndef BIRD_TESTS_GLTESTCONTEXT_H
#define BIRD_TESTS_GLTESTCONTEXT_H

#include <exception>
#include <filesystem>
#include <memory>
#include <string>

#include "platform/desktop/GlfwWindow.h"
#include "renders/GraphicsConstants.h"
#include "renders/opengl/GLApi.h"

/**
 * An OpenGL context in a small window, with the repository root as working
 * directory so that baked assets load. Restores both when destroyed; declare
 * it before anything that owns GL objects.
 */
class GLTestContext {
   public:
	GLTestContext()
		: m_previousPath(std::filesystem::current_path()),
		  m_previousPipeline(bird::currentGraphicsPipeline()) {
		std::filesystem::current_path(BIRD_SOURCE_DIR);
		bird::setCurrentGraphicsPipeline(bird::GRAPHICS_PIPELINE_OPENGL);
		try {
			m_window = std::make_unique<bird::platform::GlfwWindow>(64, 64, "bird test");
			bird::gl::loadGLFunctions();
		} catch (const std::exception& error) {
			m_window.reset();
			m_error = error.what();
		}
	}
	~GLTestContext() {
		m_window.reset();
		std::filesystem::current_path(m_previousPath);
		bird::setCurrentGraphicsPipeline(m_previousPipeline);
	}
	GLTestContext(const GLTestContext&) = delete;
	GLTestContext& operator=(const GLTestContext&) = delete;

	bool available() const {
		return m_window != nullptr;
	}
	/** Why no context is available. */
	const std::string& error() const {
		return m_error;
	}

   private:
	std::filesystem::path m_previousPath;
	decltype(bird::currentGraphicsPipeline()) m_previousPipeline;
	std::unique_ptr<bird::platform::GlfwWindow> m_window;
	std::string m_error;
};

#endif	// BIRD_TESTS_GLTESTCONTEXT_H
