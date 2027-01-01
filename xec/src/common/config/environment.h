#pragma once

#include "common/config/config_error.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xenon::config {

    namespace fs = std::filesystem;

    struct RequiredFn {
        std::vector<std::string> module_path;
        std::string name;
        std::vector<std::string> params;
        std::vector<std::string> returns;
    };

    // Required signatures put accepted return types before `::`, followed by
    // a module-qualified function name and Xenon-style `type :: name` params.
    // The parser validates spelling and structure, not type semantics.
    std::optional<RequiredFn> parse_required_function(std::string_view text, std::string* error = nullptr);

    struct Environment {
        std::string name;
        fs::path directory;
        fs::path runtime_file;
        fs::path c_runtime_file;
        fs::path c_header_file;
        std::vector<RequiredFn> required_functions;
        std::vector<std::string> required_hooks;
    };

    Environment load_environment(const fs::path& environment_dir);

} // namespace xenon::config
