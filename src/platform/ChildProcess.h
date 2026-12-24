#ifndef BIRD_PLATFORM_CHILDPROCESS_H
#define BIRD_PLATFORM_CHILDPROCESS_H

#include <cstdint>
#include <string>
#include <vector>

namespace bird::platform {

/** Path of the running program. @throws std::runtime_error where unsupported. */
std::string executablePath();

/** Another program started by this one, ended together with this object. Desktop only. */
class ChildProcess {
   public:
	/**
	 * @param program Path of the executable.
	 * @param arguments Passed verbatim; no shell interprets them.
	 * @param windowOffset Pixels between the window of this program, as placed
	 *        at launch, and that of the new one. Windows only.
	 * @throws std::runtime_error when the program cannot start.
	 */
	ChildProcess(const std::string& program, const std::vector<std::string>& arguments,
			int windowOffset = 0);
	~ChildProcess();

	ChildProcess(ChildProcess&& other) noexcept;
	ChildProcess(const ChildProcess&) = delete;
	ChildProcess& operator=(const ChildProcess&) = delete;
	ChildProcess& operator=(ChildProcess&&) = delete;

	bool running();

   private:
	/** Windows: process handle. Elsewhere: process id. 0 once released. */
	intptr_t m_process = 0;
};

}  // namespace bird::platform

#endif	// BIRD_PLATFORM_CHILDPROCESS_H
