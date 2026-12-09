#pragma once

#include "common/config/optimisation.h"
#include "common/config/toolchain_config.h"

#include <filesystem>
#include <vector>

namespace xenon::config {

    struct Project {
        std::string name;
        std::string executable_name;
        std::vector<std::filesystem::path> source_files;
        Target target;
        Optimisation optimisation = Optimisation::debug;
        std::filesystem::path output;
    };

    struct ResolvedConfig {
        Project project;
        std::filesystem::path project_directory;
        std::filesystem::path installation_root;
        std::filesystem::path stdlib_directory;
    };

} // namespace xenon::config
