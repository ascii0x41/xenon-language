# `xec` command-line reference

```text
xec <build|check|init> [project] [options]
```

The project path defaults to the current directory.

| Command | Description |
| --- | --- |
| `xec init [project]` | Create a project using a target configured for the host. |
| `xec check [project]` | Parse and check the project's source files. |
| `xec build [project]` | Check and build the project. |
| `xec -h [command]` | Show command help. |
| `xec --version` | Show the compiler version. |

Build and check accept:

| Option | Description |
| --- | --- |
| `--target <name-or-file>` | Override the project target with a named toolchain target or project-local target TOML path. Environment selection still comes from that target. |
| `--optimisation <debug\|release>` | Override the project's optimisation setting. |
| `-o, --output <path>` | Override the build output path. A relative CLI path is resolved from the current working directory. |
| `-h, --help` | Show help. |

Project configuration is documented in [xenon.toml](xenon-toml.md). The CLI
output override remains available; output generation is not yet implemented
by the compiler backend.
