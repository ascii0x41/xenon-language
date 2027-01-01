# Xenon v0.1.4

## Getting Started With Xenon

### Requirements

- **Python 3**
- **CMake**
- **A C compiler** (Clang recommended)

> Python and CMake are only needed to build `xec`. The C compiler is used by
> `xec` to compile generated C and the runtime into Xenon executables.

### Build the compiler

```bash
git clone https://github.com/ascii0x41/xenon-language.git
cd xenon-language
python installer.py
```

This builds the compiler, `xec`, and installs it so that you can run it from your terminal.

> On some systems the Python 3 command is `python3` rather than `python`.

### Check the installation

```bash
xec help
```

This lists the available commands.

### Create your first project

```bash
mkdir hello
cd hello
xec init
```

`xec init` sets up a project in the current directory. It creates:

- `xenon.toml`, the project file. It lists the project's source files and settings. See [xenon.toml](docs/compiler/xenon-toml.md).
- `src/main.xe`, the main module, containing the program's entry point `main.main` and the following program:

```xenon
module main;

func main() {
    println("Hello, world!");
}
```

### Build and run your project

```bash
xec build
```

This compiles the project and writes the executable to the `build` directory, named after the project. Run it:

```bash
./build/hello          # Linux and macOS
```

```bat
build\hello.exe        :: Windows
```

You should see:

```bash
Hello, world!
```

### Commands

| Command | What it does |
| --- | --- |
| `xec init` | Create a new project in the current directory |
| `xec check` | Parse and check the project for errors without producing an executable |
| `xec build` | Check the project and compile it to an executable |
| `xec help` | List the available commands |

For every command and flag, see [CLI usage](docs/compiler/cli.md).

## Tests and development tools

Configure with `-DXENON_BUILD_TOOLS=ON` to build the parser, lexer, verifier,
and test utilities. Use `xenon-verify file.xe` to run parsing and semantic
analysis on one source file with the hosted runtime. Run the C++ test suites
with:

```bash
ctest --test-dir build --output-on-failure
```

Language fixtures are grouped under `tests/parser` and `tests/lexer`; their
Litmus manifests are in `tests/`.

## Authors

*Gabriel Aryee* - Lead developer
