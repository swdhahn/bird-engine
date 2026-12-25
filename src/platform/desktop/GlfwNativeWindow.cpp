#include "GlfwNativeWindow.h"

// Apart from GlfwWindow.cpp: these headers bring in Xlib and Windows macros.
#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#elif defined(__APPLE__)
#define GLFW_EXPOSE_NATIVE_COCOA
#else
#define GLFW_EXPOSE_NATIVE_X11
#endif
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

namespace bird::platform {

NativeWindow glfwNativeWindow(GLFWwindow* window) {
	NativeWindow native;
#if defined(_WIN32)
	native.system = WindowSystem::Win32;
	native.display = GetModuleHandle(nullptr);
	native.window = reinterpret_cast<uintptr_t>(glfwGetWin32Window(window));
#elif defined(__APPLE__)
	native.system = WindowSystem::Cocoa;
	native.window = reinterpret_cast<uintptr_t>(glfwGetCocoaWindow(window));
#else
	native.system = WindowSystem::Xlib;
	native.display = glfwGetX11Display();
	native.window = static_cast<uintptr_t>(glfwGetX11Window(window));
#endif
	return native;
}

}  // namespace bird::platform
