#include "SaveGame.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
#include <pwd.h>
#include <unistd.h>
#endif

namespace bird {

namespace fs = std::filesystem;

namespace {

std::string getEnvVar(const char* name) {
	const char* val = std::getenv(name);
	return val ? std::string(val) : std::string();
}

[[noreturn]] void rejectPath(const char* parameter, const std::string& value, const char* reason) {
	throw std::invalid_argument(
			std::string("SaveGame: ") + parameter + " " + reason + ": '" + value + "'");
}

/**
 * True for names that do not stay in their directory: "", ".", "..", and
 * variants such as ".. ", because Windows strips trailing dots and spaces.
 */
bool isDotName(const std::string& name) {
	return name.find_first_not_of(". ") == std::string::npos;
}

/** Rejects what no file or application name may hold, on every platform. */
void validateCharacters(const char* parameter, const std::string& value) {
	if (value.empty()) {
		throw std::invalid_argument(std::string("SaveGame: ") + parameter + " must not be empty");
	}
	if (value.find('\0') != std::string::npos) rejectPath(parameter, value, "contains a null byte");
	// Drive letters ("C:x") and NTFS alternate data streams ("file:stream").
	if (value.find(':') != std::string::npos) rejectPath(parameter, value, "contains a colon");
}

void validateAppName(const std::string& appName) {
	validateCharacters("appName", appName);
	if (isDotName(appName) || appName.find_first_of("/\\") != std::string::npos) {
		rejectPath("appName", appName, "is not a plain directory name");
	}
}

/**
 * Checks the text itself rather than fs::path, whose notion of an absolute
 * path differs per platform: "/etc" is not absolute on Windows.
 */
void validateRelativeFile(const std::string& relativeFile) {
	validateCharacters("relativeFile", relativeFile);
	if (relativeFile.front() == '/' || relativeFile.front() == '\\') {
		rejectPath("relativeFile", relativeFile, "must be relative, not rooted");
	}
	size_t begin = 0;
	while (begin <= relativeFile.size()) {
		const size_t end = std::min(relativeFile.find_first_of("/\\", begin), relativeFile.size());
		if (isDotName(relativeFile.substr(begin, end - begin))) {
			rejectPath("relativeFile", relativeFile, "contains an empty or dot-only segment");
		}
		begin = end + 1;
	}
}

/**
 * Joins a validated file name to its base directory, then confirms that the
 * result lies inside once links in the existing part of the path are followed.
 * O(path segments).
 * @throws std::invalid_argument when the file would lie outside base.
 * @throws std::runtime_error when the path cannot be resolved.
 */
std::string resolveInside(const fs::path& base, const std::string& relativeFile) {
	validateRelativeFile(relativeFile);
	const fs::path target = (base / relativeFile).lexically_normal();
	std::error_code baseError;
	std::error_code targetError;
	const fs::path realBase = fs::weakly_canonical(base, baseError);
	const fs::path realTarget = fs::weakly_canonical(target, targetError);
	if (baseError || targetError) {
		throw std::runtime_error("SaveGame: cannot resolve '" + target.string() + "'");
	}
	const auto [baseEnd, targetRest] =
			std::mismatch(realBase.begin(), realBase.end(), realTarget.begin(), realTarget.end());
	if (baseEnd != realBase.end() || targetRest == realTarget.end()) {
		rejectPath("relativeFile", relativeFile, "leaves the application directory");
	}
	return target.string();
}

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
std::string resolvePosixHome() {
	std::string home = getEnvVar("HOME");
	if (!home.empty()) return home;
	if (struct passwd* pw = getpwuid(getuid()); pw && pw->pw_dir) {
		return std::string(pw->pw_dir);
	}
	throw std::runtime_error(
		"SaveGame: unable to resolve HOME directory on POSIX");
}
#endif

bool writeBytesAtomically(const fs::path& targetPath, const char* data,
						  size_t size) {
	std::error_code ec;
	if (targetPath.has_parent_path()) {
		fs::create_directories(targetPath.parent_path(), ec);
		if (ec) return false;
	}

	fs::path tmpPath = targetPath;
	tmpPath += ".tmp";

	{
		std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
		if (!out.is_open()) return false;
		if (size > 0) {
			out.write(data, static_cast<std::streamsize>(size));
		}
		out.flush();
		if (!out.good()) {
			out.close();
			fs::remove(tmpPath, ec);
			return false;
		}
	}

	fs::rename(tmpPath, targetPath, ec);
	if (ec) {
		// On Windows, rename fails if target already exists; remove and retry.
		std::error_code rmEc;
		fs::remove(targetPath, rmEc);
		ec.clear();
		fs::rename(tmpPath, targetPath, ec);
		if (ec) {
			fs::remove(tmpPath, rmEc);
			return false;
		}
	}
	return true;
}

}  // namespace

std::string SaveGame::getUserDataDirectory(const std::string& appName) {
	validateAppName(appName);

#if defined(_WIN32)
	std::string appData = getEnvVar("APPDATA");
	if (appData.empty()) {
		std::string userProfile = getEnvVar("USERPROFILE");
		if (userProfile.empty()) {
			throw std::runtime_error(
				"SaveGame: neither APPDATA nor USERPROFILE is set");
		}
		return (fs::path(userProfile) / "AppData" / "Roaming" / appName)
			.string();
	}
	return (fs::path(appData) / appName).string();

#elif defined(__APPLE__)
	const std::string home = resolvePosixHome();
	return (fs::path(home) / "Library" / "Application Support" / appName)
		.string();

#elif defined(__ANDROID__)
	return (fs::path("/data/data") / appName / "files").string();

#elif defined(__EMSCRIPTEN__)
	return (fs::path("/persistent") / appName).string();

#else
	// Linux / BSD / POSIX following the XDG Base Directory Specification.
	std::string xdgDataHome = getEnvVar("XDG_DATA_HOME");
	if (!xdgDataHome.empty() && fs::path(xdgDataHome).is_absolute()) {
		return (fs::path(xdgDataHome) / appName).string();
	}
	const std::string home = resolvePosixHome();
	return (fs::path(home) / ".local" / "share" / appName).string();
#endif
}

std::string SaveGame::getConfigDirectory(const std::string& appName) {
	validateAppName(appName);

#if defined(_WIN32) || defined(__APPLE__) || defined(__ANDROID__) || \
	defined(__EMSCRIPTEN__)
	return (fs::path(getUserDataDirectory(appName)) / "config").string();
#else
	std::string xdgConfigHome = getEnvVar("XDG_CONFIG_HOME");
	if (!xdgConfigHome.empty() && fs::path(xdgConfigHome).is_absolute()) {
		return (fs::path(xdgConfigHome) / appName).string();
	}
	const std::string home = resolvePosixHome();
	return (fs::path(home) / ".config" / appName).string();
#endif
}

std::string SaveGame::getSaveFilePath(const std::string& appName,
									  const std::string& relativeFile) {
	return resolveInside(getUserDataDirectory(appName), relativeFile);
}

std::string SaveGame::getConfigFilePath(const std::string& appName,
										const std::string& relativeFile) {
	return resolveInside(getConfigDirectory(appName), relativeFile);
}

bool SaveGame::ensureDirectoryExists(const std::string& dirPath) {
	if (dirPath.empty()) return false;
	std::error_code ec;
	if (fs::exists(dirPath, ec)) {
		return fs::is_directory(dirPath, ec);
	}
	return fs::create_directories(dirPath, ec) && !ec;
}

bool SaveGame::writeTextFile(const std::string& appName,
							 const std::string& relativeFile,
							 const std::string& content) {
	const fs::path path(getSaveFilePath(appName, relativeFile));
	return writeBytesAtomically(path, content.data(), content.size());
}

std::optional<std::string> SaveGame::tryReadTextFile(
	const std::string& appName, const std::string& relativeFile) {
	const fs::path path(getSaveFilePath(appName, relativeFile));
	std::ifstream in(path, std::ios::binary);
	if (!in.is_open()) return std::nullopt;
	std::ostringstream oss;
	oss << in.rdbuf();
	if (!in.good() && !in.eof()) return std::nullopt;
	return oss.str();
}

std::string SaveGame::readTextFile(const std::string& appName,
								   const std::string& relativeFile) {
	auto result = tryReadTextFile(appName, relativeFile);
	return result ? *result : std::string();
}

bool SaveGame::writeBinaryFile(const std::string& appName,
							   const std::string& relativeFile,
							   const std::vector<uint8_t>& bytes) {
	const fs::path path(getSaveFilePath(appName, relativeFile));
	return writeBytesAtomically(
		path, reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

std::optional<std::vector<uint8_t>> SaveGame::readBinaryFile(
	const std::string& appName, const std::string& relativeFile) {
	const fs::path path(getSaveFilePath(appName, relativeFile));
	std::ifstream in(path, std::ios::binary | std::ios::ate);
	if (!in.is_open()) return std::nullopt;
	const std::streamsize size = in.tellg();
	if (size < 0) return std::nullopt;
	in.seekg(0, std::ios::beg);
	std::vector<uint8_t> buf(static_cast<size_t>(size));
	if (size > 0 &&
		!in.read(reinterpret_cast<char*>(buf.data()), size)) {
		return std::nullopt;
	}
	return buf;
}

bool SaveGame::fileExists(const std::string& appName,
						  const std::string& relativeFile) {
	const fs::path path(getSaveFilePath(appName, relativeFile));
	std::error_code ec;
	return fs::is_regular_file(path, ec);
}

bool SaveGame::deleteFile(const std::string& appName,
						  const std::string& relativeFile) {
	const fs::path path(getSaveFilePath(appName, relativeFile));
	std::error_code ec;
	return fs::remove(path, ec) && !ec;
}

}  // namespace bird
