#pragma once

#include "common/config/cli_args.h"
#include "common/config/config_error.h"
#include "common/config/project_config.h"
#include "common/config/resolved_configs.h"
#include "common/config/toolchain_config.h"

#include <filesystem>

namespace xenon::config {

    namespace fs = std::filesystem;

    inline constexpr const char* default_output = "build/";
    inline constexpr Optimisation default_optimisation = Optimisation::debug;

    ResolvedConfig load_and_resolve(const CLIArgs& cli, const fs::path& installation_root);

} // namespace xenon::config
