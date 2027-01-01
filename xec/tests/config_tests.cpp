#include "common/config/config_resolver.h"
#include "common/config/environment.h"
#include "common/config/project_config.h"
#include "common/config/toolchain_config.h"
#include "common/installation/installation_paths.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace fs = std::filesystem;
using namespace xenon::config;

namespace {

    class TemporaryDirectory {
    public:
        TemporaryDirectory() {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            path_ = fs::temp_directory_path() / ("xec-config-tests-" + std::to_string(stamp));
            fs::create_directories(path_);
        }

        ~TemporaryDirectory() {
            std::error_code ec;
            fs::remove_all(path_, ec);
        }

        const fs::path& path() const { return path_; }

    private:
        fs::path path_;
    };

    void require(bool condition, std::string_view message) {
        if (!condition) {
            throw std::runtime_error(std::string(message));
        }
    }

    void write_file(const fs::path& path, std::string_view content) {
        fs::create_directories(path.parent_path());
        std::ofstream output(path);
        output << content;
        if (!output) {
            throw std::runtime_error("could not write test file: " + path.string());
        }
    }

    template <typename Function>
    void expect_config_error(Function&& function, std::string_view expected) {
        try {
            std::invoke(std::forward<Function>(function));
        } catch (const ConfigError& error) {
            require(std::string_view(error.what()).find(expected) != std::string_view::npos,
                    std::string("unexpected diagnostic: ") + error.what());
            return;
        }
        throw std::runtime_error("expected ConfigError containing: " + std::string(expected));
    }

    std::string target_table(std::string_view extra = "") {
        return "[targets.test-linux]\n"
               "llvm_triple = \"x86_64-unknown-linux-gnu\"\n"
               "pointer_width = 64\n"
               "null_address = 0\n"
               "environment = \"hosted\"\n" + std::string(extra);
    }

    std::string valid_toolchain(std::string_view extra_toolchain = "",
                                std::string_view targets = {}) {
        return "[toolchain]\nversion = \"0.1.4\"\n" + std::string(extra_toolchain) +
               "\n" + (targets.empty() ? target_table() : std::string(targets));
    }

    void write_environment(const fs::path& root, std::string_view name = "hosted",
                           std::string_view functions =
                               "required_functions = [\"i32 | void :: main.main(usize :: argc, **u8 :: argv)\"]\n",
                           std::string_view hooks =
                               "required_hooks = [\"xenon__panic\", \"xenon__exit\"]\n",
                           std::string_view extra = "") {
        const fs::path directory = root / "environments" / name;
        write_file(directory / "environment.toml",
                   "name = \"" + std::string(name) + "\"\n" + std::string(functions) +
                   std::string(hooks) + std::string(extra));
        write_file(directory / "runtime.xe", "");
        write_file(directory / "libruntime.c", "");
        write_file(directory / "libruntime.h", "");
    }

    void write_project(const fs::path& root, std::string_view project_table =
                           "name = \"Example\"\n"
                           "executable_name = \"example-app\"\n"
                           "source_files = [\"src/main.xe\"]\n",
                       std::string_view build_table =
                           "target = \"test-linux\"\n"
                           "optimisation = \"debug\"\n",
                       std::string_view extra = "") {
        write_file(root / "xenon.toml", "[project]\n" + std::string(project_table) +
                   "\n[build]\n" + std::string(build_table) + std::string(extra));
        write_file(root / "src/main.xe", "module main;\n");
    }

    void test_toolchain_config() {
        TemporaryDirectory temporary;
        const fs::path config = temporary.path() / "config.toml";
        write_file(config, valid_toolchain());
        Toolchain loaded = load_toolchain_config(config);
        require(loaded.version == "0.1.4", "toolchain version was not loaded");
        require(loaded.targets.at("test-linux").entry_arguments, "entry_arguments must default to true");

        write_file(config, valid_toolchain("", target_table("entry_arguments = false\n")));
        loaded = load_toolchain_config(config);
        require(!loaded.targets.at("test-linux").entry_arguments, "entry_arguments=false was ignored");

        write_file(config, "[toolchain]\n");
        expect_config_error([&] { (void)load_toolchain_config(config); }, "toolchain.version");

        write_file(config, "[toolchain]\nversion = \"v1\"\n");
        expect_config_error([&] { (void)load_toolchain_config(config); }, "major.minor.patch");

        write_file(config, "[toolchain]\nversion = \"1.2.3\"\n[targets]\n");
        expect_config_error([&] { (void)load_toolchain_config(config); }, "at least one target");

        write_file(config, valid_toolchain("extra = true\n"));
        expect_config_error([&] { (void)load_toolchain_config(config); }, "unknown key 'toolchain.extra'");

        write_file(config, valid_toolchain("", target_table("unknown = 1\n")));
        expect_config_error([&] { (void)load_toolchain_config(config); }, "unknown key 'targets.test-linux.unknown'");

        write_file(config, valid_toolchain("", R"([targets."bad.name"]
llvm_triple = "x86_64-unknown-linux-gnu"
pointer_width = 64
null_address = 0
environment = "hosted"
)"));
        expect_config_error([&] { (void)load_toolchain_config(config); }, "invalid target name");

        write_file(config, valid_toolchain("", R"([targets.test-linux]
llvm_triple = "x86_64-unknown-linux-gnu"
pointer_width = 24
null_address = 0
environment = "hosted"
)"));
        expect_config_error([&] { (void)load_toolchain_config(config); }, "pointer_width");

        write_file(config, valid_toolchain("", R"([targets.test-linux]
llvm_triple = "x86_64-unknown-linux-gnu"
pointer_width = 16
null_address = -1
environment = "hosted"
)"));
        expect_config_error([&] { (void)load_toolchain_config(config); }, "non-negative");

        write_file(config, valid_toolchain("", R"([targets.test-linux]
llvm_triple = "x86_64-unknown-linux-gnu"
pointer_width = 16
null_address = 65536
environment = "hosted"
)"));
        expect_config_error([&] { (void)load_toolchain_config(config); }, "does not fit in 16 bits");

        write_file(config, R"([toolchain]
version = "1.2.3"
[targets.test-linux]
llvm_triple = "x86_64-unknown-linux-gnu"
pointer_width = 64
null_address = 0
)");
        expect_config_error([&] { (void)load_toolchain_config(config); }, "targets.test-linux.environment");
    }

    void test_required_function_parsing() {
        std::string parse_error;
        const auto parsed = parse_required_function(
            "i32 | void :: main.main(usize :: argc, **u8 :: argv,)", &parse_error);
        require(parsed.has_value(), "valid required function was rejected: " + parse_error);
        require(parsed->module_path == std::vector<std::string>{"main"}, "module path was parsed incorrectly");
        require(parsed->name == "main", "function name was parsed incorrectly");
        require(parsed->params == std::vector<std::string>({"usize", "**u8"}), "parameter types were parsed incorrectly");
        require(parsed->returns == std::vector<std::string>({"i32", "void"}), "return alternatives were parsed incorrectly");

        const auto void_return = parse_required_function("void :: app.start()");
        require(void_return && void_return->returns == std::vector<std::string>{"void"},
                "explicit void return type was not parsed");

        const auto void_pointer = parse_required_function("*void :: app.ptr(*mut void :: ptr)");
        require(void_pointer && void_pointer->params == std::vector<std::string>{"*mut void"},
                "raw pointers to void should be valid signature types");

        const auto nested_type = parse_required_function(
            "bool :: app.run(&mut pkg.%Record :: record, [4]f64 :: values)");
        require(nested_type && nested_type->params.size() == 2, "nested Xenon type spelling was rejected");

        std::string reason;
        require(!parse_required_function("broken", &reason), "malformed required function was accepted");
        require(!parse_required_function("i32 :: main::main()", &reason),
                "non-Xenon qualified path was accepted");
        require(!parse_required_function("main.main() -> void", &reason),
                "legacy return-type suffix syntax was accepted");
        require(!parse_required_function("i32 :: main.main(i32)", &reason),
                "parameter without a declaration name was accepted");
        require(!parse_required_function("i32 :: main.main(void :: value)", &reason),
                "void was accepted as a parameter type");
        require(!parse_required_function("i32 :: main.main([@@]i32 :: values)", &reason),
                "invalid array-type expression characters were accepted");
    }

    void test_environment_loading() {
        TemporaryDirectory temporary;
        write_environment(temporary.path());
        Environment environment = load_environment(temporary.path() / "environments" / "hosted");
        require(environment.name == "hosted", "environment name was not loaded");
        require(environment.runtime_file.filename() == "runtime.xe", "runtime path was not resolved");
        require(environment.required_hooks.size() == 2, "required hooks were not loaded");
        require(environment.required_functions.size() == 1, "required function was not loaded");

        const fs::path directory = temporary.path() / "environments" / "hosted";
        write_file(directory / "environment.toml",
                   "name = \"hosted\"\nrequired_functions = [\"void :: main.main()\"]\n"
                   "required_hooks = []\nunknown = true\n");
        expect_config_error([&] { (void)load_environment(directory); }, "unknown key 'unknown'");

        write_file(directory / "environment.toml",
                   "name = \"elsewhere\"\nrequired_functions = [\"void :: main.main()\"]\nrequired_hooks = []\n");
        expect_config_error([&] { (void)load_environment(directory); }, "does not match its directory name");

        write_file(directory / "environment.toml",
                   "required_functions = [\"void :: main.main()\"]\nrequired_hooks = []\n");
        expect_config_error([&] { (void)load_environment(directory); }, "missing required key 'name'");

        write_file(directory / "environment.toml",
                   "name = \"hosted\"\nrequired_functions = []\nrequired_hooks = []\n");
        expect_config_error([&] { (void)load_environment(directory); }, "required_functions' must not be empty");

        write_file(directory / "environment.toml",
                   "name = \"hosted\"\nrequired_functions = [\"malformed\"]\nrequired_hooks = []\n");
        expect_config_error([&] { (void)load_environment(directory); }, "invalid required function \"malformed\"");
        expect_config_error([&] { (void)load_environment(directory); }, "environment.toml");

        write_file(directory / "environment.toml",
                   "name = \"hosted\"\nrequired_functions = [\"void :: main.main()\"]\n"
                   "required_hooks = []\n");
        Environment no_hooks = load_environment(directory);
        require(no_hooks.required_hooks.empty(), "empty required_hooks must be accepted");

        write_file(directory / "environment.toml",
                   "name = \"hosted\"\nrequired_functions = [\"void :: main.main()\"]\n");
        expect_config_error([&] { (void)load_environment(directory); }, "missing required key 'required_hooks'");

        write_file(directory / "environment.toml",
                   "name = \"hosted\"\nrequired_functions = [\"void :: main.main()\"]\nrequired_hooks = []\n");
        fs::remove(directory / "runtime.xe");
        expect_config_error([&] { (void)load_environment(directory); }, "runtime.xe");
        write_file(directory / "runtime.xe", "");

        fs::remove(directory / "libruntime.h");
        expect_config_error([&] { (void)load_environment(directory); }, "libruntime.h");
    }

    void test_project_loading() {
        TemporaryDirectory temporary;
        const fs::path project = temporary.path();
        const fs::path config = project / "xenon.toml";
        write_project(project);
        ProjectConfig loaded = load_project_config(config);
        require(loaded.name == "Example", "project name was not loaded");
        require(loaded.executable_name == "example-app", "executable_name was not loaded");
        require(loaded.source_files.size() == 1, "source files were not loaded");

        write_project(project, "name = \"Example\"\nsource_files = [\"src/main.xe\"]\n");
        expect_config_error([&] { (void)load_project_config(config); }, "project.executable_name");

        write_project(project, "name = \"Example\"\nexecutable_name = \"bad.exe\"\nsource_files = [\"src/main.xe\"]\n");
        expect_config_error([&] { (void)load_project_config(config); }, "must match");

        write_project(project, "name = \"Example\"\nexecutable_name = \"example\"\n"
                               "source_files = [\"src/main.xe\", \"src/./main.xe\"]\n");
        expect_config_error([&] { (void)load_project_config(config); }, "duplicate source path");

        write_project(project, "name = \"Example\"\nexecutable_name = \"example\"\nsource_files = []\n");
        expect_config_error([&] { (void)load_project_config(config); }, "must list at least one file");

        write_project(project, "name = \"Example\"\nexecutable_name = \"example\"\n"
                               "source_files = [\"src/main.xe\"]\n",
                      "target = \"test-linux\"\noptimisation = \"fast\"\n");
        expect_config_error([&] { (void)load_project_config(config); }, "must be \"debug\" or \"release\"");

        write_project(project, "name = \"Example\"\nexecutable_name = \"example\"\n"
                               "source_files = [\"src/main.xe\"]\nextra = true\n");
        expect_config_error([&] { (void)load_project_config(config); }, "unknown key 'project.extra'");

        write_project(project, "name = \"Example\"\nexecutable_name = \"example\"\n"
                               "source_files = [\"src/main.xe\"]\n",
                      "target = \"test-linux\"\nunknown = true\n");
        expect_config_error([&] { (void)load_project_config(config); }, "unknown key 'build.unknown'");

        write_project(project, "name = \"Example\"\nexecutable_name = \"example-app\"\n"
                               "source_files = [\"src/main.xe\"]\n",
                      "target = \"test-linux\"\noutput = \"build/bin\"\n");
        expect_config_error([&] { (void)load_project_config(config); }, "unknown key 'build.output'");

        write_project(project, "name = \"Example\"\nexecutable_name = \"example\"\n"
                               "source_files = [\"src/main.xe\"]\n",
                      "target = \"test-linux\"\nenvironment = \"hosted\"\n");
        expect_config_error([&] { (void)load_project_config(config); }, "the environment is determined by the target");

        write_project(project, "name = \"Example\"\nexecutable_name = \"example\"\n"
                               "source_files = [\"src/main.xe\"]\n",
                      "target = \"test-linux\"\n", "\n[capabilities]\nfloating_point = false\n");
        expect_config_error([&] { (void)load_project_config(config); },
                            "floating point is not configurable; it follows from the target");
    }

    void test_target_resolution() {
        TemporaryDirectory temporary;
        const fs::path install = temporary.path() / "install";
        const fs::path project = temporary.path() / "project";
        write_file(install / "config" / "config.toml",
                   "[toolchain]\nversion = \"0.1.4\"\n" +
                   target_table() +
                   "\n[targets.test-windows]\nllvm_triple = \"x86_64-pc-windows-msvc\"\n"
                   "pointer_width = 64\nnull_address = 0\nenvironment = \"hosted\"\n"
                   "entry_arguments = false\n");
        write_environment(install);
        write_project(project);
        CLIArgs args;
        args.project_dir = project;

        ResolvedConfig resolved = load_and_resolve(args, install);
        require(resolved.project.target.name == "test-linux", "named target was not resolved");
        require(resolved.project.target.loaded_environment->name == "hosted", "target environment was not loaded");
        require(resolved.project.target.effective_required_functions()[0].params.size() == 2,
                "entry arguments should preserve original parameters");
        args.output = install / "overridden-output";
        resolved = load_and_resolve(args, install);
        require(resolved.project.output == *args.output, "CLI output override was not preserved");
        args.output.reset();
        args.optimisation = "release";
        resolved = load_and_resolve(args, install);
        require(resolved.project.optimisation == Optimisation::release,
                "CLI optimisation override did not take precedence");
        args.optimisation.reset();

        args.target = "missing";
        expect_config_error([&] { (void)load_and_resolve(args, install); }, "test-linux, test-windows");

        write_file(project / "targets" / "custom.toml",
                   "llvm_triple = \"aarch64-unknown-linux-gnu\"\n"
                   "pointer_width = 64\nnull_address = 0\nenvironment = \"hosted\"\n");
        args.target = "targets/custom.toml";
        resolved = load_and_resolve(args, install);
        require(resolved.project.target.name == "custom", "project-local target name was not inferred from its file");
        require(resolved.project.target.llvm_triple == "aarch64-unknown-linux-gnu",
                "project-local target was not loaded");

        write_file(project / "targets" / "invalid.toml",
                   "name = \"bad\"\nllvm_triple = \"aarch64-unknown-linux-gnu\"\n"
                   "pointer_width = 64\nnull_address = 0\nenvironment = \"hosted\"\n");
        args.target = "targets/invalid.toml";
        expect_config_error([&] { (void)load_and_resolve(args, install); }, "unknown key 'name'");

        args.target = "test-windows";
        resolved = load_and_resolve(args, install);
        const auto effective = resolved.project.target.effective_required_functions();
        require(effective[0].params.empty(), "entry_arguments=false did not strip parameters");
        require(resolved.project.target.loaded_environment->required_functions[0].params.size() == 2,
                "effective required functions mutated environment definitions");

        write_environment(install, "alternate");
        write_file(install / "config" / "config.toml",
                   "[toolchain]\nversion = \"0.1.4\"\n" + target_table("entry_arguments = true\n"));
        write_file(install / "config" / "config.toml",
                   "[toolchain]\nversion = \"0.1.4\"\n[targets.test-linux]\n"
                   "llvm_triple = \"x86_64-unknown-linux-gnu\"\npointer_width = 64\n"
                   "null_address = 0\nenvironment = \"alternate\"\n");
        args.target.reset();
        resolved = load_and_resolve(args, install);
        require(resolved.project.target.loaded_environment->name == "alternate",
                "target environment selection was not respected");

        write_project(project, "name = \"Example\"\nexecutable_name = \"example-app\"\n"
                               "source_files = [\"src/main.xe\"]\n",
                      "target = \"test-linux\"\nenvironment = \"hosted\"\n");
        expect_config_error([&] { (void)load_and_resolve(args, install); },
                            "the environment is determined by the target");
    }

    void test_installation_discovery() {
        const auto actual = xenon::installation::InstallationPaths::discover();
        require(actual.executable == fs::canonical(actual.executable), "running executable path was not canonicalized");
        require(actual.root == actual.executable.parent_path().parent_path(),
                "installation root was not derived from the executable directory");
        require(actual.config == actual.root / "config", "config resource is not installation-relative");

        TemporaryDirectory temporary;
        const fs::path root = temporary.path() / "relocated";
        fs::create_directories(root / "bin");
        const fs::path copied_executable = root / "bin" / "xec";
        fs::copy_file(actual.executable, copied_executable);
        const auto relocated = xenon::installation::InstallationPaths::from_executable_path(copied_executable);
        require(relocated.root == root, "relocated installation root was not discovered");

        const fs::path link_directory = temporary.path() / "links";
        fs::create_directories(link_directory);
        const fs::path link = link_directory / "xec";
        std::error_code ec;
        fs::create_symlink(copied_executable, link, ec);
        if (!ec) {
            const auto through_link = xenon::installation::InstallationPaths::from_executable_path(link);
            require(through_link.root == root, "executable symlink was not resolved before deriving root");
        }

        const fs::path override_root = temporary.path() / "test-root";
        const auto overridden = xenon::installation::InstallationPaths::discover_for_testing(override_root);
        require(overridden.root == fs::absolute(override_root).lexically_normal(),
                "test installation-root override was ignored");
    }

    void test_host_target_selection() {
        Toolchain toolchain;
        Target linux_target;
        linux_target.name = "x86_64-linux";
        linux_target.llvm_triple = "x86_64-unknown-linux-gnu";
        toolchain.targets.emplace(linux_target.name, linux_target);
        Target windows;
        windows.name = "x86_64-windows";
        windows.llvm_triple = "x86_64-pc-windows-msvc";
        toolchain.targets.emplace(windows.name, windows);
        require(select_host_target(toolchain, "AMD64", "Linux") == "x86_64-linux",
                "Linux host target was not selected");
        require(select_host_target(toolchain, "x86_64", "Windows") == "x86_64-windows",
                "Windows host target was not selected");
        require(!select_host_target(toolchain, "arm64", "Darwin"),
                "an unconfigured macOS target must not be invented");
    }

} // namespace

int main() {
    try {
        test_toolchain_config();
        test_required_function_parsing();
        test_environment_loading();
        test_project_loading();
        test_target_resolution();
        test_installation_discovery();
        test_host_target_selection();
        std::cout << "All Xenon configuration tests passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Configuration test failed: " << error.what() << '\n';
        return 1;
    }
}
