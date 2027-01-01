# `xenon.toml`

Every Xenon project has a `xenon.toml` at its root:

```toml
[project]
name = "My Project"
executable_name = "my_project"
source_files = ["src/main.xe", "libs/utils.xe"]

[build]
target = "x86_64-linux"
optimisation = "release"
```

## Project settings

- `project.name` is the required, free-text display name.
- `project.executable_name` is required and has no extension. It must match
  `[A-Za-z_][A-Za-z0-9_-]*`.
- `project.source_files` is a required, non-empty list of paths relative to the
  project root. Every listed source file must exist, and paths may not be
  repeated after normalisation.

## Build settings

- `build.target` is required. It selects a named target from the installed
  `config/config.toml`, or names a project-local target TOML file.
- `build.optimisation` is optional: `debug` is the default; `release` is the
  other supported value.

A target may be selected by its toolchain name:

```toml
[build]
target = "x86_64-linux"
```

Or a project can define one in a TOML file whose top-level keys are the same
target keys as a `[targets.<name>]` table:

```toml
[build]
target = "targets/custom-linux.toml"
```

The local file must not have a table header or a `name` key. Its file stem is
the target name. A target defines its compiler target triple (`llvm_triple`),
pointer width, null address,
and environment, with optional `cpu` and `entry_arguments` values. The target
selects the environment; the project cannot select or override an environment.
The selected environment supplies the runtime files, required functions, and
required hooks.

Unknown tables and keys are errors. There is no project-level `environment`,
`output`, or `[capabilities]` setting. Floating-point support follows from the
target and is not configurable. Use the `--output` CLI option to override the
build output directory.
