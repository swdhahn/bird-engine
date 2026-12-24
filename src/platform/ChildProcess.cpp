#include "ChildProcess.h"

#include <stdexcept>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif (defined(__linux__) && !defined(__ANDROID__)) || defined(__APPLE__)
#define BIRD_POSIX_PROCESSES
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
extern char** environ;
#endif

namespace bird::platform {

#if defined(_WIN32)
namespace {

/** Quotes one argument by the rules of CommandLineToArgvW. */
std::string quoted(const std::string& argument) {
	std::string result = "\"";
	size_t slashes = 0;
	for (const char character : argument) {
		if (character == '\\') {
			slashes++;
			continue;
		}
		// Backslashes are literal, except those before a quotation mark.
		result.append(character == '"' ? slashes * 2 + 1 : slashes, '\\');
		slashes = 0;
		result += character;
	}
	result.append(slashes * 2, '\\');
	return result + '"';
}

/** Ends every child with this program, even after a crash. */
HANDLE childJob() {
	static const HANDLE job = [] {
		const HANDLE created = CreateJobObjectA(nullptr, nullptr);
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
		limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		if (created != nullptr) {
			SetInformationJobObject(
					created, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
		}
		return created;
	}();
	return job;
}

}  // namespace

std::string executablePath() {
	char path[MAX_PATH];
	const DWORD length = GetModuleFileNameA(nullptr, path, MAX_PATH);
	if (length == 0 || length == MAX_PATH) {
		throw std::runtime_error("ChildProcess: cannot locate this program");
	}
	return std::string(path, length);
}

ChildProcess::ChildProcess(
		const std::string& program, const std::vector<std::string>& arguments, int windowOffset) {
	std::string command = quoted(program);
	for (const std::string& argument : arguments) command += ' ' + quoted(argument);
	STARTUPINFOA own{};
	GetStartupInfoA(&own);
	STARTUPINFOA startup{};
	startup.cb = sizeof(startup);
	if ((own.dwFlags & STARTF_USEPOSITION) != 0) {
		startup.dwFlags = STARTF_USEPOSITION;
		startup.dwX = own.dwX + static_cast<DWORD>(windowOffset);
		startup.dwY = own.dwY + static_cast<DWORD>(windowOffset);
	}
	PROCESS_INFORMATION process{};
	if (!CreateProcessA(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
				nullptr, &startup, &process)) {
		throw std::runtime_error("ChildProcess: cannot start " + program + " (" +
								 std::to_string(GetLastError()) + ")");
	}
	if (childJob() != nullptr) AssignProcessToJobObject(childJob(), process.hProcess);
	CloseHandle(process.hThread);
	m_process = reinterpret_cast<intptr_t>(process.hProcess);
}

ChildProcess::~ChildProcess() {
	if (m_process == 0) return;
	const HANDLE process = reinterpret_cast<HANDLE>(m_process);
	TerminateProcess(process, 0);
	CloseHandle(process);
}

bool ChildProcess::running() {
	return m_process != 0 &&
		   WaitForSingleObject(reinterpret_cast<HANDLE>(m_process), 0) == WAIT_TIMEOUT;
}

#elif defined(BIRD_POSIX_PROCESSES)

std::string executablePath() {
	char path[4096];
#if defined(__APPLE__)
	uint32_t size = sizeof(path);
	if (_NSGetExecutablePath(path, &size) == 0) return path;
#else
	const ssize_t length = readlink("/proc/self/exe", path, sizeof(path));
	if (length > 0 && static_cast<size_t>(length) < sizeof(path)) {
		return std::string(path, static_cast<size_t>(length));
	}
#endif
	throw std::runtime_error("ChildProcess: cannot locate this program");
}

ChildProcess::ChildProcess(
		const std::string& program, const std::vector<std::string>& arguments, int) {
	std::vector<char*> argv{const_cast<char*>(program.c_str())};
	for (const std::string& argument : arguments) {
		argv.push_back(const_cast<char*>(argument.c_str()));
	}
	argv.push_back(nullptr);
	pid_t process = 0;
	const int error =
			posix_spawn(&process, program.c_str(), nullptr, nullptr, argv.data(), environ);
	if (error != 0) {
		throw std::runtime_error(
				"ChildProcess: cannot start " + program + " (" + std::to_string(error) + ")");
	}
	m_process = process;
}

ChildProcess::~ChildProcess() {
	if (!running()) return;
	const auto process = static_cast<pid_t>(m_process);
	kill(process, SIGKILL);
	waitpid(process, nullptr, 0);
}

bool ChildProcess::running() {
	if (m_process == 0) return false;
	if (waitpid(static_cast<pid_t>(m_process), nullptr, WNOHANG) == 0) return true;
	m_process = 0;	// collected; the id may now belong to somebody else
	return false;
}

#else

std::string executablePath() {
	throw std::runtime_error("ChildProcess: unsupported on this platform");
}
ChildProcess::ChildProcess(const std::string&, const std::vector<std::string>&, int) {
	throw std::runtime_error("ChildProcess: unsupported on this platform");
}
ChildProcess::~ChildProcess() = default;
bool ChildProcess::running() {
	return false;
}

#endif

ChildProcess::ChildProcess(ChildProcess&& other) noexcept
	: m_process(std::exchange(other.m_process, 0)) {}

}  // namespace bird::platform
