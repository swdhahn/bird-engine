#include "PasswordInput.h"

#include <array>
#include <cstdio>
#include <memory>
#include <stdexcept>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace bird {
namespace {

/** Fixed buffer, wiped on every way out. One byte beyond the limit reveals excess. */
template <typename Char, size_t Size>
struct WipedArray {
	std::array<Char, Size> data{};
	~WipedArray() {
		wipeMemory(data.data(), sizeof(data));
	}
};

SecretString firstLine(char* data, size_t size, const std::string& source) {
	size_t length = 0;
	while (length < size && data[length] != '\n' && data[length] != '\r') length++;
	if (length == 0) throw std::runtime_error("no password in " + source);
	if (length > kMaxPasswordBytes) throw std::runtime_error("password too long in " + source);
	if (length == size) return SecretString(data);	// the buffer ends with a zero
	data[length] = '\0';
	return SecretString(data);
}

#if !defined(_WIN32)
/** Silences the terminal, and restores it on every way out. */
class QuietTerminal {
   public:
	explicit QuietTerminal(int file) : m_file(file) {
		if (tcgetattr(file, &m_saved) != 0) throw std::runtime_error("no terminal for a password");
		termios quiet = m_saved;
		// Ctrl+C ends the line instead of killing a program that left echo off.
		quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO | ISIG);
		quiet.c_cc[VEOL] = kInterrupt;
		if (tcsetattr(file, TCSAFLUSH, &quiet) != 0) {
			throw std::runtime_error("cannot hide the password");
		}
	}
	~QuietTerminal() {
		tcsetattr(m_file, TCSAFLUSH, &m_saved);
	}
	QuietTerminal(const QuietTerminal&) = delete;
	QuietTerminal& operator=(const QuietTerminal&) = delete;

	static constexpr char kInterrupt = 3;

   private:
	int m_file;
	termios m_saved{};
};
#endif

}  // namespace

SecretString readPasswordFile(const std::string& path) {
	const std::unique_ptr<std::FILE, int (*)(std::FILE*)> file(
			std::fopen(path.c_str(), "rb"), &std::fclose);
	if (!file) throw std::runtime_error("cannot read password file " + path);
#if !defined(_WIN32)
	struct stat status{};
	if (fstat(fileno(file.get()), &status) != 0 || (status.st_mode & 077) != 0) {
		throw std::runtime_error(
				"password file " + path + " must be accessible to its owner only (chmod 600)");
	}
#endif
	std::setvbuf(file.get(), nullptr, _IONBF, 0);  // no copy left in a stream buffer
	WipedArray<char, kMaxPasswordBytes + 2> text;
	const size_t size = std::fread(text.data.data(), 1, kMaxPasswordBytes + 1, file.get());
	return firstLine(text.data.data(), size, path);
}

SecretString promptPassword(const std::string& prompt) {
	const std::string source = "the terminal input";
	WipedArray<char, kMaxPasswordBytes + 2> text;
#if defined(_WIN32)
	const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
	DWORD saved = 0;
	if (!GetConsoleMode(input, &saved)) throw std::runtime_error("no terminal for a password");
	std::fprintf(stderr, "%s", prompt.c_str());
	if (!SetConsoleMode(input, ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT)) {
		throw std::runtime_error("cannot hide the password");
	}
	WipedArray<wchar_t, kMaxPasswordBytes + 2> wide;
	DWORD length = 0;
	const BOOL read = ReadConsoleW(
			input, wide.data.data(), static_cast<DWORD>(kMaxPasswordBytes + 1), &length, nullptr);
	if (length == wide.data.size() - 1) FlushConsoleInputBuffer(input);	 // unread excess
	SetConsoleMode(input, saved);
	std::fprintf(stderr, "\n");
	if (!read || length == 0) throw std::runtime_error("no password entered");
	const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data.data(),
			static_cast<int>(length), text.data.data(), static_cast<int>(kMaxPasswordBytes + 1),
			nullptr, nullptr);
	if (size <= 0) throw std::runtime_error("password too long in " + source);
	return firstLine(text.data.data(), static_cast<size_t>(size), source);
#else
	const std::unique_ptr<std::FILE, int (*)(std::FILE*)> terminal(
			std::fopen("/dev/tty", "r+b"), &std::fclose);
	if (!terminal) throw std::runtime_error("no terminal for a password");
	const int file = fileno(terminal.get());
	std::setvbuf(terminal.get(), nullptr, _IONBF, 0);
	std::fprintf(terminal.get(), "%s", prompt.c_str());
	ssize_t size = 0;
	{
		const QuietTerminal quiet(file);
		size = ::read(file, text.data.data(), kMaxPasswordBytes + 1);
	}
	std::fprintf(terminal.get(), "\n");
	if (size <= 0 || text.data[static_cast<size_t>(size) - 1] == QuietTerminal::kInterrupt) {
		throw std::runtime_error("no password entered");
	}
	return firstLine(text.data.data(), static_cast<size_t>(size), source);
#endif
}

}  // namespace bird
