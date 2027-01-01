# Xenon compiler toolchain: specification extract

This is an extract of `docs-draft.md`, the Xenon language reference. The
Compiler Toolchain section is the specification for this task. The two
excerpts after it are the parts of the language reference it depends on.

If this extract disagrees with the task brief, this extract wins. Report the
disagreement instead of guessing.

---

## Compiler Toolchain

### Targets, environments and the runtime

- [ ] A build is defined by three things. The project file selects only the target; the target decides the environment.

  | Concept | Answers | Examples |
  |---|---|---|
  | **Target** | Where does the code run? | `x86_64-linux`, `x86_64-windows` |
  | **Environment** | What does a program look like, and what services can it assume? Fixed by the target. | `hosted` |
  | **Runtime** | What library code does every program get? | `runtime.xe` and `libruntime.c`, one pair per environment |

- [ ] Each target belongs to exactly one environment, named by the `environment` key of its target definition. A project never names an environment. `x86_64-linux` is a `hosted` target; a bare-metal target such as `thumbv6m-none-eabi` would belong to a `freestanding` environment.
- [ ] v0.1 supports `hosted` targets only (see Planned: freestanding targets).
- [ ] The language does not change with the selection. Float semantics, integer rules and every check in this document are the same on every target. Only what the spec calls *target-defined* varies: pointer width, sizes and alignments, the null address, and the C ABI.
- [ ] `xenon` names the language, the compiler is `xec`, and `xenon.toml` is the project file. Nothing else uses the name.

### Installation layout

- [ ] The toolchain installation contains:

  ```
  <installation>/
  ├── bin/
  │   └── xec
  ├── config/
  │   └── config.toml             toolchain version and the target list
  ├── environments/
  │   └── hosted/
  │       ├── environment.toml
  │       ├── runtime.xe          the Xenon half of the runtime
  │       ├── libruntime.c        the C half of the runtime
  │       └── libruntime.h        C declarations shared by the two halves
  └── stdlib/                     standard-library modules (none in v0.1)
  ```

- [ ] `xec` finds the installation from its own location: the installation directory is the parent of the directory that contains `xec`. The installation can therefore be moved or copied without reconfiguring anything.
- [ ] Every environment directory has the same four fixed file names: `environment.toml`, `runtime.xe`, `libruntime.c` and `libruntime.h`.
- [ ] `stdlib/` holds one directory per standard-library module (see Modules › Discovery). It is empty in v0.1.

### Configuration (`config/config.toml`)

- [ ] `config.toml` holds the toolchain's version and the list of targets it can build for:

  ```toml
  [toolchain]
  version = "0.1.4"

  [targets.x86_64-linux]
  llvm_triple   = "x86_64-unknown-linux-gnu"
  pointer_width = 64
  null_address  = 0
  environment   = "hosted"

  [targets.x86_64-windows]
  llvm_triple     = "x86_64-pc-windows-msvc"
  pointer_width   = 64
  null_address    = 0
  environment     = "hosted"
  entry_arguments = false
  ```

- [ ] `toolchain.version`: the toolchain's version, as `major.minor.patch`.
- [ ] Each `[targets.<name>]` table defines one target. The table's name is the name `build.target` uses (see Targets).
- [ ] An upgrade may replace `config.toml`, so edits to it can be lost. A project that needs a target the toolchain does not list defines it in the project instead (see The project file).

### Environments

- [ ] An environment is a directory under `environments/`. v0.1 has one, built into the toolchain: `hosted`. An operating system starts the program, passes it arguments (where the target has them), and receives its exit status. Standard output and error exist. User-defined environments are not supported.
- [ ] `environment.toml` describes the environment:

  ```toml
  name = "hosted"
  required_functions = [
      "i32 | void :: main.main(usize :: argc, **u8 :: argv)",
  ]
  required_hooks = ["xenon__panic", "xenon__exit", "xenon__print"]
  ```

  - `required_functions`: return types appear before `::`, followed by the module-qualified function name and Xenon-style parameter declarations. `|` lists accepted return types.
  - `required_hooks`: the C symbols the environment's `libruntime.c` must define (see The C runtime).
- [ ] `runtime.xe` is the environment's global-scope runtime file (see Runtime). `libruntime.c` and `libruntime.h` are its C half (see The C runtime).

### Targets

- [ ] A target is a `[targets.<name>]` table in `config/config.toml`, or a target file in the project (see The project file). Both use the same keys.

  | Key | Required | Meaning |
  |---|---|---|
  | `llvm_triple` | yes | The LLVM target triple. |
  | `pointer_width` | yes | 16, 32 or 64 bits: the width of `usize`, `isize` and pointers. It must agree with the triple. |
  | `null_address` | yes | The address of a null pointer (see Memory › Null). |
  | `environment` | yes | The environment this target belongs to. v0.1: `"hosted"`. |
  | `cpu` | no | The CPU model, selecting the instruction set. |
  | `entry_arguments` | no | Default `true`. When `false`, the target passes no program arguments and the entry is `i32 | void :: main.main()`. |

- [ ] Floating point is not configurable. Every target provides IEEE 754 binary32 and binary64 with the semantics in Primitives, and a project cannot change that.

### The C runtime (`libruntime.c`)

- [ ] The toolchain lowers the program's `.xe` files to C source and compiles that source together with the environment's `libruntime.c`, using a C compiler for the target's triple. The C file is the platform-specific part of the runtime, and it has two jobs: implementing the hooks, and calling the program's entry function.
- [ ] One `libruntime.c` serves every target of its environment. Differences between targets are handled in C, with the compiler's own predefined macros (`_WIN32`, `__linux__`) and with one macro the toolchain defines from the target: `XENON_ENTRY_ARGUMENTS`, which is `1` or `0` according to `entry_arguments`.
- [ ] `libruntime.h` declares everything the two halves share: the hooks, the entry function, and the typedefs `XenonChar` and `XenonRune`. The toolchain adds the environment's directory to the include path, so `libruntime.c` writes `#include "libruntime.h"`.

#### Hooks

- [ ] The Xenon runtime reaches the platform only through hooks: C functions that the environment's `libruntime.c` defines.

  | Hook | C signature |
  |---|---|
  | `xenon__panic` | `_Noreturn void xenon__panic(const uint8_t *bytes, size_t length)` |
  | `xenon__exit` | `_Noreturn void xenon__exit(int32_t code)` |
  | `xenon__print` | `void xenon__print(const uint8_t *bytes, size_t length)` |
  | `sqrt`, `sqrtf`, `exp`, `expf` | the C math library signatures |

- [ ] Strings reach hooks as a pointer and a length, the lowering described in Foreign functions. The bytes are valid UTF-8 and not NUL-terminated.
- [ ] A hook is required only if a runtime function that calls it is part of the program. Unused runtime functions are removed. `xenon__panic` is always required, because the language itself panics.
- [ ] A missing hook is a link error that names it.
- [ ] `xenon__panic` receives the panic message and must not return. It writes the message to standard error and exits with a non-zero status.
- [ ] The math hooks come from the system math library. `sqrt` and `sqrtf` must be correctly rounded, because the spec promises it.

#### Program entry and startup

- [ ] The compiler generates one function in the program: the **entry function**. It has a C ABI and a fixed name, and it calls `main.main`, passing only the parameters that `main.main` declares:

  ```c
  int32_t xenon__entry(size_t argc, uint8_t **argv);
  ```

  It returns `main`'s exit status, or 0 if `main` returns `void`. When `XENON_ENTRY_ARGUMENTS` is `0`, `libruntime.c` passes `0` and `NULL`, and a `main` that declares parameters is rejected at compile time.
- [ ] The program does no initialisation of its own. Constants and statics are evaluated at compile time (see Bindings), so there is no initialisation code and no initialisation order. Everything that runs before `xenon__entry` is the system's C runtime and `libruntime.c`.
- [ ] The system's C runtime starts the program and calls C's `main`, which `libruntime.c` defines. The toolchain links as for any C program. `xenon__exit` can call the C library's `exit`.

  ```c
  #include "libruntime.h"

  int main(int argc, char **argv) {
  #if XENON_ENTRY_ARGUMENTS
      return xenon__entry((size_t)argc, (uint8_t **)argv);
  #else
      (void)argc; (void)argv;
      return xenon__entry(0, NULL);
  #endif
  }
  ```

### The project file (`xenon.toml`)

- [ ] Example:

  ```toml
  [project]
  name = "My Project"
  executable_name = "my_project"
  source_files = ["src/main.xe", "libs/utils.xe"]

  [build]
  target       = "x86_64-linux"
  optimisation = "release"
  ```

- [ ] Keys:

  | Key | Required | Meaning |
  |---|---|---|
  | `project.name` | yes | The project's display name. Free text; it does not affect the build. |
  | `project.executable_name` | yes | The executable's file name, without an extension. It starts with a letter or `_`, followed by letters, digits, `_` or `-`. The executable is written to the `binary` directory, and on Windows targets the compiler adds `.exe`. |
  | `project.source_files` | yes | The project's source files, relative to the project root (see Modules › Discovery). |
  | `build.target` | yes | The name of a target in `config.toml`, or the path of a target file in the project (any value ending in `.toml`). The target decides the environment. |
  | `build.optimisation` | no | `"debug"` (default) or `"release"`: the optimisation level. It also determines integer overflow behaviour: debug builds panic, release builds wrap (see Primitives › Integer arithmetic). It never changes floating-point results. |

- [ ] A project may define its own target in a file: `target = "targets/arm-linux.toml"`. The file holds one target, with the keys of a `[targets.<name>]` table at its top level. It uses its environment's `libruntime.c`.
- [ ] Unknown sections and keys are errors. In particular there is no `environment` key (the target decides it) and no `[capabilities]` table (floating point is not configurable).

### Planned: freestanding targets

- [ ] Not in v0.1. Bare-metal targets such as microcontrollers are the intended second environment, `freestanding`: no operating system, no standard output, no exit status. The language already has what such programs need (raw pointers, `unsafe`, volatile access, `$[layout("C")]`, `extern`). What the toolchain would still need to define:
  - the entry contract, probably `void :: main.main()` marked `$[noreturn]`. An Arduino-style `setup()` and `loop()` would be a further environment
  - startup code and a linker script: the vector table, the initial stack pointer, initialising data and zeroing `.bss`, then calling the entry function. One `libruntime.c` per environment cannot hold startup code for every chip, so freestanding targets would need per-target `c_source` and `linker_script` keys
  - the compiler's builtins library, for CPUs without hardware floating point or 64-bit division
  - the math functions `sqrt` and `exp`, either from a math library or as compiler intrinsics
  - target features such as whether a heap allocator exists
  - a `xenon__panic` that has no standard error to write to

---

# Excerpt: Functions > Required functions

- [ ] Required functions
  - The language does not require `main`. The selected environment's `required_functions` list names the functions a program must define, with their signatures (see Compiler Toolchain › Environments). Return types are explicit.
  - The `hosted` environment requires `i32 | void :: main.main(usize :: argc, **u8 :: argv)`:
    - the argument count, and a pointer to the first of that many arguments
    - each argument is the operating system's own NUL-terminated byte string, unchanged. No encoding is guaranteed, so arguments are not `str`. Reading them requires `unsafe`.
    - the return value is the process exit code. A `void` `main` exits with code 0.
  - On a hosted target that passes no program arguments (Windows in v0.1), the entry is `i32 | void :: main.main()` (see Compiler Toolchain › Targets).
  - An entry is the widest signature the environment calls. A program may omit trailing parameters, so `main()`, `main(usize)` and `main(usize, **u8)` all satisfy the hosted entry. Parameters may not be retyped, reordered or added. The return type must be one the entry lists.
  - Attributes are not part of a signature: a `$[noreturn]` function with return type `void` satisfies a `void` requirement.

---

# Excerpt: Memory > Null

### Null

- [ ] Each target defines a null address (`null_address` in its target definition; see Compiler Toolchain › Targets). A null pointer holds that address, and `$cast(usize, p)` of a null pointer returns it. On x86-64 Linux it is `0`.
- [ ] Memory at the null address cannot be accessed through a pointer: dereferencing a null pointer always panics.
- [ ] `p == nullptr` and `p != nullptr` are valid for any raw pointer `p`.
- [ ] `nullptr == nullptr` is a compile error (no pointer context; see `nulltype`).
