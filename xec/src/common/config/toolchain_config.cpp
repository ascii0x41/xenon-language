#include "common/config/toolchain_config.h"

#include "common/config/toml_access.h"

#include <cctype>
#include <algorithm>
#include <stdexcept>

namespace xenon::config {

    namespace {

        bool valid_version(std::string_view version) {
            unsigned components = 0;
            bool digit_seen = false;
            for (const char c : version) {
                if (c >= '0' && c <= '9') {
                    digit_seen = true;
                } else if (c == '.' && digit_seen && components < 2) {
                    ++components;
                    digit_seen = false;
                } else {
                    return false;
                }
            }
            return components == 2 && digit_seen;
        }

        bool valid_target_name(std::string_view name) {
            if (name.empty()) {
                return false;
            }
            for (const char c : name) {
                const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
                const bool digit = c >= '0' && c <= '9';
                if (!letter && !digit && c != '_' && c != '-') {
                    return false;
                }
            }
            return true;
        }

        bool valid_environment_name(std::string_view name) {
            return valid_target_name(name);
        }

        std::string lowercase(std::string_view value) {
            std::string result(value);
            std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            return result;
        }

        std::string canonical_architecture(std::string_view architecture) {
            const std::string value = lowercase(architecture);
            if (value == "amd64" || value == "x64") {
                return "x86_64";
            }
            if (value == "arm64") {
                return "aarch64";
            }
            return value;
        }

        bool matches_operating_system(std::string_view value, std::string_view operating_system) {
            if (operating_system == "linux") {
                return value.find("linux") != std::string_view::npos;
            }
            if (operating_system == "windows") {
                return value.find("windows") != std::string_view::npos ||
                       value.find("win32") != std::string_view::npos ||
                       value.find("mingw") != std::string_view::npos ||
                       value.find("msvc") != std::string_view::npos;
            }
            if (operating_system == "macos") {
                return value.find("darwin") != std::string_view::npos ||
                       value.find("macos") != std::string_view::npos ||
                       value.find("apple") != std::string_view::npos;
            }
            return false;
        }

        Target parse_target(const toml::table& table, const std::string& name,
                            const std::filesystem::path& file, std::string_view prefix) {
            using namespace detail;

            if (!valid_target_name(name)) {
                fail(file, std::format("invalid target name '{}': use only letters, digits, '_' or '-'", name));
            }
            reject_unknown_keys(table,
                                {"llvm_triple", "pointer_width", "null_address", "environment",
                                 "cpu", "entry_arguments"},
                                file, prefix);

            Target target;
            target.name = name;
            target.llvm_triple = require_nonempty_string(table, "llvm_triple", file, prefix);

            const auto width = optional_integer(table, "pointer_width", file, prefix);
            if (!width) {
                fail_at(file, table, std::format("missing required key '{}pointer_width'", prefix));
            }
            if (*width != 16 && *width != 32 && *width != 64) {
                fail_at(file, *table.get("pointer_width"),
                        std::format("'{}pointer_width' must be 16, 32 or 64, found {}", prefix, *width));
            }
            target.pointer_width = static_cast<unsigned>(*width);

            const auto address = optional_integer(table, "null_address", file, prefix);
            if (!address) {
                fail_at(file, table, std::format("missing required key '{}null_address'", prefix));
            }
            if (*address < 0) {
                fail_at(file, *table.get("null_address"),
                        std::format("'{}null_address' must be non-negative", prefix));
            }
            target.null_address = static_cast<std::uint64_t>(*address);
            if (target.pointer_width < 64) {
                const std::uint64_t max_address = (std::uint64_t{1} << target.pointer_width) - 1;
                if (target.null_address > max_address) {
                    fail_at(file, *table.get("null_address"),
                            std::format("'{}null_address' does not fit in {} bits",
                                        prefix, target.pointer_width));
                }
            }

            target.environment = require_nonempty_string(table, "environment", file, prefix);
            if (!valid_environment_name(target.environment)) {
                fail_at(file, *table.get("environment"),
                        std::format("'{}environment' must be a directory name containing only letters, digits, '_' or '-'",
                                    prefix));
            }

            target.cpu = optional_nonempty_string(table, "cpu", file, prefix);
            if (const toml::node* node = table.get("entry_arguments")) {
                const toml::value<bool>* value = node->as_boolean();
                if (value == nullptr) {
                    fail_at(file, *node,
                            std::format("'{}entry_arguments' must be a boolean, found {}", prefix, type_name(*node)));
                }
                target.entry_arguments = value->get();
            }

            // TODO: Validate that llvm_triple's architecture agrees with pointer_width.
            // This build has no LLVM target-triple API dependency.
            return target;
        }

    } // namespace

    std::vector<RequiredFn> Target::effective_required_functions() const {
        if (!loaded_environment) {
            throw std::logic_error("cannot resolve required functions before loading the target environment");
        }
        std::vector<RequiredFn> functions = loaded_environment->required_functions;
        if (!entry_arguments) {
            for (RequiredFn& function : functions) {
                function.params.clear();
            }
        }
        return functions;
    }

    Toolchain load_toolchain_config(const std::filesystem::path& config_file) {
        using namespace detail;

        const toml::table root = parse_file(config_file);
        reject_unknown_keys(root, {"toolchain", "targets"}, config_file, "");
        const toml::table* toolchain_table = optional_table(root, "toolchain", config_file, "");
        if (toolchain_table == nullptr) {
            fail(config_file, "missing required table [toolchain]");
        }
        reject_unknown_keys(*toolchain_table, {"version"}, config_file, "toolchain.");

        Toolchain result;
        result.version = require_nonempty_string(*toolchain_table, "version", config_file, "toolchain.");
        if (!valid_version(result.version)) {
            fail_at(config_file, *toolchain_table->get("version"),
                    "'toolchain.version' must follow major.minor.patch");
        }

        const toml::table* targets = optional_table(root, "targets", config_file, "");
        if (targets == nullptr || targets->empty()) {
            fail_at(config_file, root, "missing required target: [targets.<name>] must define at least one target");
        }
        for (auto&& [key, node] : *targets) {
            const std::string name(key.str());
            const toml::table* target_table = node.as_table();
            if (target_table == nullptr) {
                fail_at(config_file, node,
                        std::format("'targets.{}' must be a table, found {}", name, type_name(node)));
            }
            result.targets.emplace(name, parse_target(*target_table, name, config_file,
                                                       "targets." + name + "."));
        }
        return result;
    }

    Target load_project_target(const std::filesystem::path& target_file, const std::string& target_name) {
        using namespace detail;

        const toml::table root = parse_file(target_file);
        const Target target = parse_target(root, target_name, target_file, "");
        return target;
    }

    std::optional<std::string> select_host_target(const Toolchain& toolchain,
                                                  std::string_view architecture,
                                                  std::string_view operating_system) {
        std::string os = lowercase(operating_system);
        if (os == "darwin" || os == "osx" || os == "macos") {
            os = "macos";
        } else if (os == "win32" || os == "win64") {
            os = "windows";
        }
        const std::string arch = canonical_architecture(architecture);
        std::vector<std::string> matches;
        for (const auto& [name, target] : toolchain.targets) {
            const std::string triple = lowercase(target.llvm_triple);
            const bool architecture_matches =
                triple.starts_with(arch + "-") ||
                (arch == "aarch64" && triple.starts_with("arm64-"));
            if (architecture_matches &&
                matches_operating_system(triple, os)) {
                matches.push_back(name);
            }
        }
        if (matches.size() == 1) {
            return matches.front();
        }
        return std::nullopt;
    }

} // namespace xenon::config
