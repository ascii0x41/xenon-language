#pragma once

#include "common/config/environment.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xenon::config {

    struct Target {
        std::string name;
        std::string llvm_triple;
        unsigned pointer_width = 0;
        std::uint64_t null_address = 0;
        std::string environment;
        std::optional<std::string> cpu;
        bool entry_arguments = true;
        std::shared_ptr<const Environment> loaded_environment;

        std::vector<RequiredFn> effective_required_functions() const;
    };

    struct Toolchain {
        std::string version;
        std::map<std::string, Target> targets;
    };

    Toolchain load_toolchain_config(const std::filesystem::path& config_file);
    Target load_project_target(const std::filesystem::path& target_file, const std::string& target_name);
    std::optional<std::string> select_host_target(const Toolchain& toolchain,
                                                  std::string_view architecture,
                                                  std::string_view operating_system);

} // namespace xenon::config
