#include "common/config/project_config.h"

#include "common/config/optimisation.h"
#include "common/config/toml_access.h"

#include <set>

namespace xenon::config {

    namespace {

        bool valid_executable_name(std::string_view name) {
            if (name.empty()) {
                return false;
            }
            const auto first = static_cast<unsigned char>(name.front());
            if (!((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z') || first == '_')) {
                return false;
            }
            for (const char c : name.substr(1)) {
                const auto value = static_cast<unsigned char>(c);
                if (!((value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z') ||
                      (value >= '0' && value <= '9') || c == '_' || c == '-')) {
                    return false;
                }
            }
            return true;
        }

    } // namespace

    ProjectConfig load_project_config(const fs::path& config_file) {
        using namespace detail;

        const toml::table root = parse_file(config_file);
        if (const toml::node* capabilities = root.get("capabilities")) {
            fail_at(config_file, *capabilities,
                    "floating point is not configurable; it follows from the target");
        }
        reject_unknown_keys(root, {"project", "build"}, config_file, "");

        const toml::table* project = optional_table(root, "project", config_file, "");
        if (project == nullptr) {
            fail(config_file, "missing required table [project]");
        }
        reject_unknown_keys(*project, {"name", "executable_name", "source_files"}, config_file, "project.");

        ProjectConfig config;
        config.name = require_string(*project, "name", config_file, "project.");
        config.executable_name = require_nonempty_string(*project, "executable_name", config_file, "project.");
        if (!valid_executable_name(config.executable_name)) {
            fail_at(config_file, *project->get("executable_name"),
                    "'project.executable_name' must match [A-Za-z_][A-Za-z0-9_-]* and have no extension");
        }

        const auto files = optional_string_array(*project, "source_files", config_file, "project.");
        if (!files) {
            fail_at(config_file, *project, "missing required key 'project.source_files'");
        }
        if (files->empty()) {
            fail_at(config_file, *project->get("source_files"),
                    "'project.source_files' must list at least one file");
        }
        std::set<fs::path> normalised_files;
        for (const std::string& file : *files) {
            if (file.empty()) {
                fail_at(config_file, *project->get("source_files"),
                        "'project.source_files' must not contain an empty path");
            }
            const fs::path source_path(file);
            if (source_path.is_absolute()) {
                fail_at(config_file, *project->get("source_files"),
                        "'project.source_files' paths must be relative to the project root");
            }
            const fs::path normalised = source_path.lexically_normal();
            if (!normalised_files.insert(normalised).second) {
                fail_at(config_file, *project->get("source_files"),
                        std::format("duplicate source path after normalisation: '{}'", file));
            }
            config.source_files.push_back(source_path);
        }

        const toml::table* build = optional_table(root, "build", config_file, "");
        if (build == nullptr) {
            fail(config_file, "missing required table [build]");
        }
        if (const toml::node* environment = build->get("environment")) {
            fail_at(config_file, *environment, "the environment is determined by the target");
        }
        reject_unknown_keys(*build, {"target", "optimisation"}, config_file, "build.");
        config.build.target = require_nonempty_string(*build, "target", config_file, "build.");
        config.build.optimisation = optional_string(*build, "optimisation", config_file, "build.");
        if (config.build.optimisation && !parse_optimisation(*config.build.optimisation)) {
            fail_at(config_file, *build->get("optimisation"),
                    std::format("'build.optimisation' must be \"debug\" or \"release\", found \"{}\"",
                                *config.build.optimisation));
        }
        return config;
    }

} // namespace xenon::config
