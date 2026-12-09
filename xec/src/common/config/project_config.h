#pragma once

#include "common/config/config_error.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace xenon::config {

    namespace fs = std::filesystem;

    struct BuildConfig {
        std::string target;
        std::optional<std::string> optimisation;
    };

    struct ProjectConfig {
        std::string name;
        std::string executable_name;
        std::vector<fs::path> source_files;
        BuildConfig build;
    };

    inline fs::path project_config_path(const fs::path& project_dir) {
        return project_dir / "xenon.toml";
    }

    ProjectConfig load_project_config(const fs::path& config_file);

} // namespace xenon::config
