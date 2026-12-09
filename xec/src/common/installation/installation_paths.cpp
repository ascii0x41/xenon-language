#include "installation_paths.h"

#include <cerrno>
#include <stdexcept>
#include <system_error>
#include <vector>

#ifdef _WIN32
    #define NOMINMAX
    #include <windows.h>
#elif defined(__APPLE__)
    #include <mach-o/dyld.h>
#elif defined(__linux__)
    #include <unistd.h>
#endif

namespace xenon::installation {

namespace fs = std::filesystem;

namespace {

    InstallationPaths paths_from_root(const fs::path& root, const fs::path& executable) {
        return InstallationPaths{
            .executable = executable,
            .root = root,
            .config = root / "config",
            .environments = root / "environments",
            .stdlib = root / "stdlib",
        };
    }

    fs::path resolve_executable(const fs::path& executable) {
        std::error_code ec;
        const fs::path resolved = fs::canonical(executable, ec);
        if (ec) {
            throw std::runtime_error(
                "Could not resolve executable path '" + executable.string() + "': " + ec.message());
        }
        return resolved;
    }

}

// ------------------------------------------------------------
// Find the running executable
// ------------------------------------------------------------

fs::path InstallationPaths::find_executable() {

#ifdef _WIN32

    std::vector<wchar_t> buffer(1024);

    while (true) {
        DWORD length = GetModuleFileNameW(
            nullptr,
            buffer.data(),
            static_cast<DWORD>(buffer.size())
        );

        if (length == 0) {
            throw std::runtime_error("Could not obtain the running executable path.");
        }

        if (length < buffer.size()) {
            return fs::path(buffer.data());
        }

        buffer.resize(buffer.size() * 2);
    }

#elif defined(__APPLE__)

    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);

    std::vector<char> buffer(size);

    if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
        throw std::runtime_error("Could not obtain the running executable path.");
    }

    return fs::path(buffer.data());

#elif defined(__linux__)

    std::vector<char> buffer(1024);

    while (true) {
        ssize_t length = readlink(
            "/proc/self/exe",
            buffer.data(),
            buffer.size()
        );

        if (length < 0) {
            throw std::runtime_error("Could not obtain the running executable path from /proc/self/exe: " +
                                     std::error_code(errno, std::generic_category()).message());
        }

        if (static_cast<size_t>(length) < buffer.size()) {
            return fs::path(std::string(buffer.data(), static_cast<size_t>(length)));
        }

        buffer.resize(buffer.size() * 2);
    }

#else

    throw std::runtime_error(
        "Executable discovery is not supported on this platform."
    );

#endif
}


// ------------------------------------------------------------
// Discover installation directories
// ------------------------------------------------------------

InstallationPaths InstallationPaths::discover() {
    return from_executable_path(find_executable());
}

InstallationPaths InstallationPaths::from_executable_path(const fs::path& executable) {
    const fs::path resolved = resolve_executable(executable);
    const fs::path bin_directory = resolved.parent_path();
    if (bin_directory.empty() || bin_directory.parent_path().empty()) {
        throw std::runtime_error("Could not derive installation root from executable path '" +
                                 resolved.string() + "'.");
    }
    return paths_from_root(bin_directory.parent_path(), resolved);
}

InstallationPaths InstallationPaths::discover_for_testing(const fs::path& installation_root) {
    std::error_code ec;
    const fs::path root = fs::absolute(installation_root, ec).lexically_normal();
    if (ec) {
        throw std::runtime_error("Could not resolve test installation root '" +
                                 installation_root.string() + "': " + ec.message());
    }
    return paths_from_root(root, root / "bin" / "xec");
}


}