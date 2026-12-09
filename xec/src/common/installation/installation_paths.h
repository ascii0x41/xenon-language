#pragma once

#include <filesystem>

namespace fs = std::filesystem;

namespace xenon::installation {

struct InstallationPaths {
    fs::path executable;
    fs::path root;
    fs::path config;
    fs::path environments;
    fs::path stdlib;

    static InstallationPaths discover();
    static InstallationPaths from_executable_path(const fs::path& executable);
    static InstallationPaths discover_for_testing(const fs::path& installation_root);

private:
    static fs::path find_executable();
};

inline const InstallationPaths& g_installation_paths() {
    static const InstallationPaths paths = InstallationPaths::discover();
    return paths;
}
}