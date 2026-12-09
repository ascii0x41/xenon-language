#include "common/config/config_resolver.h"

#include <algorithm>
#include <format>
#include <memory>
#include <set>
#include <system_error>

namespace xenon::config {

    namespace {

        fs::path absolute_normalised(const fs::path& path) {
            std::error_code ec;
            const fs::path absolute = fs::absolute(path, ec);
            if (ec) {
                throw ConfigError(std::format("could not resolve path '{}': {}", path.string(), ec.message()));
            }
            return absolute.lexically_normal();
        }

        std::string available_targets(const Toolchain& toolchain) {
            std::string result;
            for (const auto& [name, target] : toolchain.targets) {
                (void)target;
                if (!result.empty()) {
                    result += ", ";
                }
                result += name;
            }
            return result.empty() ? "(none)" : result;
        }

        Target resolve_target(const std::string& selection, const Toolchain& toolchain, const fs::path& project_dir,
                              const fs::path& project_config) {
            if (selection.ends_with(".toml")) {
                const fs::path relative_path(selection);
                if (relative_path.is_absolute()) {
                    throw ConfigError("project-local target TOML path must be relative to the project root",
                                      project_config);
                }
                const fs::path target_file = (project_dir / relative_path).lexically_normal();
                return load_project_target(target_file, relative_path.stem().string());
            }

            const auto found = toolchain.targets.find(selection);
            if (found == toolchain.targets.end()) {
                throw ConfigError(
                    std::format("unknown target '{}'; available targets: {}", selection, available_targets(toolchain)),
                    project_config);
            }
            return found->second;
        }

    } // namespace

    ResolvedConfig load_and_resolve(const CLIArgs& cli, const fs::path& installation_root_in) {
        const fs::path installation_root = absolute_normalised(installation_root_in);
        const fs::path project_dir = absolute_normalised(cli.project_dir);
        const fs::path project_file = project_config_path(project_dir);
        const ProjectConfig project_config = load_project_config(project_file);
        const Toolchain toolchain = load_toolchain_config(installation_root / "config" / "config.toml");

        const std::string& target_selection = cli.target ? *cli.target : project_config.build.target;
        Target target = resolve_target(target_selection, toolchain, project_dir, project_file);

        const fs::path environment_dir = installation_root / "environments" / target.environment;
        auto environment = std::make_shared<Environment>(load_environment(environment_dir));
        target.loaded_environment = std::move(environment);

        Optimisation optimisation = default_optimisation;
        const std::optional<std::string>& optimisation_text =
            cli.optimisation ? cli.optimisation : project_config.build.optimisation;
        if (optimisation_text) {
            const auto parsed = parse_optimisation(*optimisation_text);
            if (!parsed) {
                const std::string message = std::format("optimisation must be \"debug\" or \"release\", found \"{}\"",
                                                        *optimisation_text);
                if (cli.optimisation) {
                    throw ConfigError("--" + message);
                }
                throw ConfigError("'build.optimisation' " + message, project_file);
            }
            optimisation = *parsed;
        }

        fs::path output;
        if (cli.output) {
            output = absolute_normalised(*cli.output);
        } else {
            output = (project_dir / default_output).lexically_normal();
        }
        if (!output.has_filename() && output.has_relative_path()) {
            output = output.parent_path();
        }

        Project project;
        project.name = project_config.name;
        project.executable_name = project_config.executable_name;
        project.target = std::move(target);
        project.optimisation = optimisation;
        project.output = std::move(output);

        std::set<fs::path> seen_sources;
        for (const fs::path& relative : project_config.source_files) {
            const fs::path absolute = (project_dir / relative).lexically_normal();
            std::error_code ec;
            if (!fs::is_regular_file(absolute, ec)) {
                throw ConfigError(std::format("source file '{}' not found (resolved to '{}')",
                                              relative.string(), absolute.string()),
                                  project_file);
            }
            const fs::path canonical = fs::weakly_canonical(absolute, ec);
            if (ec) {
                throw ConfigError(std::format("could not resolve source file '{}': {}",
                                              absolute.string(), ec.message()),
                                  project_file);
            }
            if (!seen_sources.insert(canonical).second) {
                throw ConfigError(std::format("source file '{}' is listed more than once", relative.string()),
                                  project_file);
            }
            project.source_files.push_back(absolute);
        }

        return ResolvedConfig{
            .project = std::move(project),
            .project_directory = project_dir,
            .installation_root = installation_root,
            .stdlib_directory = installation_root / "stdlib",
        };
    }

} // namespace xenon::config
