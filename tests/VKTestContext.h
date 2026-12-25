#ifndef BIRD_TESTS_VKTESTCONTEXT_H
#define BIRD_TESTS_VKTESTCONTEXT_H

#include <gtest/gtest.h>

#include <exception>
#include <filesystem>
#include <memory>
#include <string>

#include "platform/desktop/GlfwWindow.h"
#include "renders/GraphicsConstants.h"
#include "renders/vulkan/VKContext.h"
#include "renders/vulkan/VKSurface.h"
#include "renders/vulkan/VKSwapChain.h"

/**
 * A Vulkan context, on request with a small window, and the repository root as
 * working directory so that baked assets load. Restores that when destroyed;
 * declare it before anything that draws. Messages of the validation layer,
 * where it is installed, fail the test.
 */
class VKTestContext {
   public:
	enum class Output { Offscreen, Window };

	explicit VKTestContext(Output output = Output::Offscreen)
		: m_previousPath(std::filesystem::current_path()),
		  m_previousPipeline(bird::currentGraphicsPipeline()) {
		std::filesystem::current_path(BIRD_SOURCE_DIR);
		bird::setCurrentGraphicsPipeline(bird::GRAPHICS_PIPELINE_VULKAN);
		try {
			start(output == Output::Window);
		} catch (const std::exception& error) {
			m_error = error.what();
			return;
		}
		m_messages = bird::vk::VKInstance::validationMessageCount();
		m_context = std::make_unique<bird::vk::VKContext>(m_device);
	}
	~VKTestContext() {
		m_swapChain.reset();
		m_context.reset();
		m_device.reset();
		m_window.reset();
		std::filesystem::current_path(m_previousPath);
		bird::setCurrentGraphicsPipeline(m_previousPipeline);
		if (m_error.empty()) {
			EXPECT_EQ(bird::vk::VKInstance::validationMessageCount(), m_messages)
					<< "the log shows what the validation layer found";
		}
	}
	VKTestContext(const VKTestContext&) = delete;
	VKTestContext& operator=(const VKTestContext&) = delete;

	bool available() const {
		return m_context != nullptr;
	}
	/** Why no context is available. */
	const std::string& error() const {
		return m_error;
	}
	bird::vk::VKContext& get() const {
		return *m_context;
	}
	/** Shows images in the window, where one was asked for. */
	bird::vk::VKSwapChain& swapChain() const {
		return *m_swapChain;
	}

   private:
	void start(bool withWindow) {
		auto instance = std::make_shared<bird::vk::VKInstance>();
		if (!withWindow) {
			m_device = std::make_shared<bird::vk::VKDevice>(instance, VK_NULL_HANDLE);
			return;
		}
		m_window = std::make_unique<bird::platform::GlfwWindow>(64, 64, "bird test");
		const bird::NativeWindow window = m_window->nativeWindow();
		const VkSurfaceKHR surface = bird::vk::createSurface(instance->handle(), window);
		m_device = std::make_shared<bird::vk::VKDevice>(instance, surface);
		m_swapChain = std::make_unique<bird::vk::VKSwapChain>(m_device, surface, window);
	}

	std::filesystem::path m_previousPath;
	decltype(bird::currentGraphicsPipeline()) m_previousPipeline;
	std::unique_ptr<bird::platform::GlfwWindow> m_window;
	std::shared_ptr<bird::vk::VKDevice> m_device;
	std::unique_ptr<bird::vk::VKSwapChain> m_swapChain;
	std::unique_ptr<bird::vk::VKContext> m_context;
	uint32_t m_messages = 0;
	std::string m_error;
};

#endif	// BIRD_TESTS_VKTESTCONTEXT_H
