#include "common/cli/cli_parser.h"
#include "common/config/config_resolver.h"
#include "common/config/config_error.h"
#include "common/diagnostics/diagnostic_formatter.h"
#include "common/installation/installation_paths.h"
#include "common/source/source_file_manager.h"
#include "compiler/compiler.h"

#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

std::string toml_escape(std::string_view value) {
    std::string escaped;
    for (const char c : value) {
        switch (c) {
            case '\\': escaped += "\\\\"; break;
            case '"': escaped += "\\\""; break;
            case '\n': escaped += "\\n"; break;
            case '\r': escaped += "\\r"; break;
            case '\t': escaped += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) {
                    escaped += std::format("\\u{:04X}", static_cast<unsigned char>(c));
                } else {
                    escaped += c;
                }
                break;
        }
    }
    return escaped;
}

std::string sanitise_executable_name(std::string_view directory_name) {
    std::string name;
    name.reserve(directory_name.size());
    for (const char c : directory_name) {
        const auto value = static_cast<unsigned char>(c);
        const bool valid = (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z') ||
                           (value >= '0' && value <= '9') || c == '_' || c == '-';
        name += valid ? c : '_';
    }
    if (name.empty()) {
        name = "program";
    } else if (!((name.front() >= 'A' && name.front() <= 'Z') ||
                 (name.front() >= 'a' && name.front() <= 'z') || name.front() == '_')) {
        name.insert(name.begin(), '_');
    }
    return name;
}

std::string host_architecture() {
#if defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    return "aarch64";
#elif defined(__i386__) || defined(_M_IX86)
    return "i386";
#elif defined(__arm__) || defined(_M_ARM)
    return "arm";
#else
    return "unknown";
#endif
}

std::string host_operating_system() {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#elif defined(__linux__)
    return "linux";
#else
    return "unknown";
#endif
}

std::string available_target_names(const xenon::config::Toolchain& toolchain) {
    std::string names;
    for (const auto& [name, target] : toolchain.targets) {
        (void)target;
        if (!names.empty()) {
            names += ", ";
        }
        names += name;
    }
    return names.empty() ? "(none)" : names;
}

void ensure_output_file(std::ofstream& file, const std::string& path) {
    if (!file) {
        throw std::runtime_error("Could not write file: " + path);
    }
}

} // namespace

int main(int argc, char* argv[]) {
    try {

        if (argc == 1) {
            std::cout << XEC_VERSION << "\n";
            xenon::cli::CLIParser::print_usage();

            return 0;
        }
        const xenon::config::CLIArgs args = xenon::cli::CLIParser::parse_cli(argc, argv);

        auto diagnostic_formatter = xenon::diagnostics::DiagnosticFormatter(
            xenon::diagnostics::FormatOptions{
                .color = args.show_color
            }
        );

        auto diagnostic_collector = xenon::diagnostics::DiagnosticCollector();

        if (args.command == "help") {
            xenon::cli::CLIParser::print_usage(args.help_command);
            return 0;
        }
        if (args.command == "version") {
            std::cout << XEC_VERSION << "\n";
            return 0;
        }


        if (args.command == "init") {
            const std::filesystem::path project = std::filesystem::absolute(args.project_dir).lexically_normal();
            const std::filesystem::path project_name_path = project.filename().empty()
                ? project.parent_path()
                : project;
            const std::string project_name = project_name_path.filename().string();

            const std::filesystem::path toml = project / "xenon.toml";
            if (!std::filesystem::exists(toml)) {
                const auto& installation = xenon::installation::g_installation_paths();
                const xenon::config::Toolchain toolchain =
                    xenon::config::load_toolchain_config(installation.config / "config.toml");
                const auto target = xenon::config::select_host_target(
                    toolchain, host_architecture(), host_operating_system());
                if (!target) {
                    throw xenon::config::ConfigError(
                        std::format("no configured target matches this host ({}-{}); available targets: {}",
                                    host_architecture(), host_operating_system(),
                                    available_target_names(toolchain)),
                        installation.config / "config.toml");
                }

                std::filesystem::create_directories(project / "src");
                std::ofstream out(toml);
                ensure_output_file(out, toml.string());
                out << "[project]\nname = \"" << toml_escape(project_name)
                    << "\"\nexecutable_name = \"" << sanitise_executable_name(project_name)
                    << "\"\nsource_files = [\"src/main.xe\"]\n\n"
                       "[build]\ntarget = \"" << *target << "\"\noptimisation = \"debug\"\n";
                if (!out) {
                    throw std::runtime_error("Could not finish writing file: " + toml.string());
                }
            } else {
                std::filesystem::create_directories(project / "src");
            }

            const std::filesystem::path main = project / "src/main.xe";
            if (!std::filesystem::exists(main)) {
                std::ofstream out(main);
                ensure_output_file(out, main.string());
                out << "module main;\n\nfunc main() {\n    println(\"Hello, world!\");\n}\n";
                if (!out) {
                    throw std::runtime_error("Could not finish writing file: " + main.string());
                }
            }

            std::cout << "Initialized Xenon project at " << project << '\n';
            return 0;
        }

        const auto& installation = xenon::installation::g_installation_paths();
        xenon::config::ResolvedConfig resolved;
        try {
            resolved = xenon::config::load_and_resolve(args, installation.root);
        } catch (const xenon::config::ConfigError& error) {
            std::cerr << error.what() << '\n';
            return 1;
        }



        xenon::CompilationResult result = xenon::compiler::Compiler::compile(
            resolved, args.command == "build");

        diagnostic_collector.merge(result.diagnostics());

        auto output = diagnostic_formatter.format_all(diagnostic_collector, xenon::source::g_source_file_manager);
        auto success = result.success() ? 0 : 1;

        std::cout << output << "\n\n" << (
            diagnostic_collector.has_fatal_errors() ? "Task failed with fatal errors"
            : diagnostic_collector.has_errors() ? "Task failed with errors"
            : diagnostic_collector.warning_count() > 0 ? std::format("Task succeeded with {} warning(s)", diagnostic_collector.warning_count())
            : "Task suceeded"
        ) << std::endl;

        return success;

    } catch (const std::invalid_argument& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}
