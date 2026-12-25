#ifndef BIRD_GLFW_NATIVE_WINDOW_H
#define BIRD_GLFW_NATIVE_WINDOW_H

#include "../../renders/Window.h"

struct GLFWwindow;

namespace bird::platform {

/** The operating system's handles of a GLFW window. */
NativeWindow glfwNativeWindow(GLFWwindow* window);

}  // namespace bird::platform

#endif	// BIRD_GLFW_NATIVE_WINDOW_H
