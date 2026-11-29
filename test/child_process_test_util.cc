#include "child_process_test_util.h"

#include "jspp/Macro.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <string>

#ifdef _WIN32
#include <process.h>

JSPP_WARNING_GUARD_BEGIN
#include <windows.h>
JSPP_WARNING_GUARD_END
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif

namespace {

constexpr char const* kChildEnvVar = "JSPP_TEST_CHILD";

std::string selfExePath() {
    // Resolve the current executable independent of the working directory and
    // the build layout (single/multi-config generators, with/without the
    // .exe suffix).
#if defined(_WIN32)
    char buffer[MAX_PATH];
    if (GetModuleFileNameA(nullptr, buffer, MAX_PATH) > 0) {
        return buffer;
    }
#elif defined(__APPLE__)
    uint32_t    size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) == 0) {
        // The buffer holds a C string including the terminating NUL; build
        // from c_str() so the embedded NUL does not stay inside the string
        // (it would truncate any later shell command built from the path).
        return std::string(buffer.c_str());
    }
#else
    char buffer[4096];
    auto len = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (len > 0) {
        buffer[len] = '\0';
        return buffer;
    }
#endif
    // Fallback for platforms without the APIs above.
    for (auto const* rel : {"bin/jspp_test.exe", "../bin/jspp_test.exe", "./jspp_test.exe"}) {
        if (std::filesystem::exists(rel)) {
            return std::filesystem::absolute(rel).string();
        }
    }
    return {};
}

} // namespace

namespace jspp_test {

bool inChildProcess() {
#ifdef _WIN32
    char*  buf = nullptr;
    size_t len = 0;
    if (_dupenv_s(&buf, &len, kChildEnvVar) == 0 && buf != nullptr) {
        bool enabled = (len > 1); // "1" including the terminator
        free(buf);
        return enabled;
    }
    return false;
#else
    return std::getenv(kChildEnvVar) != nullptr;
#endif
}

int spawnSelfChild(std::string const& filter) {
    auto exe = selfExePath();
    REQUIRE_FALSE(exe.empty());
    // An embedded NUL would silently truncate the shell command built below.
    REQUIRE(exe.find('\0') == std::string::npos);

#ifdef _WIN32
    _putenv("JSPP_TEST_CHILD=1");
    // _spawnl does not quote arguments itself: quote the filter so the child
    // receives it as a single argv entry.
    auto quotedFilter = "\"" + filter + "\"";
    auto code = _spawnl(_P_WAIT, exe.c_str(), exe.c_str(), quotedFilter.c_str(), nullptr);
    _putenv("JSPP_TEST_CHILD=");
#else
    setenv(kChildEnvVar, "1", 1);
    // Single quotes: neither the path nor the filter contains characters that
    // need escaping inside them.
    auto command = "'" + exe + "' '" + filter + "'";
    auto code    = std::system(command.c_str());
    unsetenv(kChildEnvVar);
#endif
    return code;
}

} // namespace jspp_test
