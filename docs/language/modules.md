# Modules

## Files and module declarations

- [ ] One source file is one module. There are no inline modules.
- [ ] A file that begins with `module path;` declares a named module. `path` is one or more identifiers joined by `.` (`module physics.units;`).
- [ ] A file without a `module` declaration is a **global-scope file** (see [Global scope](#global-scope)).
- [ ] `import` declarations follow the `module` declaration (or open a global-scope file) and come before every other declaration.
- [ ] A module's name comes only from its declaration. File names and directories are irrelevant, and the analyser never assumes a layout.
- [ ] Nesting is only naming: `a` and `a.b` may both exist and have no relationship. A prefix alone is not a module, so `import verification;` is an error if only `verification.age` exists.

## Discovery

- [ ] The project's modules are exactly the files listed in `project.source_files` in `xenon.toml`, with paths relative to the project root (the directory containing `xenon.toml`). Nothing in the project is discovered automatically.
- [ ] Standard-library modules are the one exception. They are found under `<installation>/stdlib/<name>/module.toml` and parsed only when a module imports them (see Compiler Toolchain › Standard Library).
- [ ] Every standard-library module is named under the reserved root `std` (`std.math`, `std.io`). A user module whose name is `std` or starts with `std.` is an error. A new standard-library module can therefore never clash with an existing program.
- [ ] The environment supplies `runtime.xe`, a global-scope file that is not listed in `source_files` (see [Runtime](runtime.md)).
- [ ] Errors:
  - two files declaring the same module name
  - the same file listed twice
  - importing a module that no file declares
  - an import cycle, including a module importing itself
- [ ] Every function in the environment's `required_functions` list must exist with a matching signature (see [Functions › Required functions](functions.md)).

## Imports

- [ ] `import path;` imports a whole module. There are no aliases, globs, item imports or `use`.
- [ ] An imported module's items are named by its full path: after `import utils.helpers;`, write `utils.helpers.f()`. There is no last-segment shorthand.
- [ ] There is no `crate`, `self` or `super` path root.
- [ ] Imports are not transitive and are never re-exported. If `a` imports `b`, a module that imports `a` must also import `b` to name `b`'s items.
- [ ] An import whose module is never named produces a warning.

## Paths

- [ ] `.` separates module path segments and reaches a module's or type's members: `math.add`, `physics.$K_E`, `geometry.%Point`, `%Counter.total`, `geometry.%Point.origin()`, `%Vector2.$ZERO`.
- [ ] `%` accesses a value's field or method: `particle%position`, `vector%length()`. It is never a namespace separator.
- [ ] `::` is used only between a type and a declaration name, as in `f64 :: value`.
- [ ] Sigils keep paths unambiguous: `$` marks constants and intrinsics, `%` marks types, and plain identifiers are modules, functions and variables.

## Name lookup

- [ ] An unqualified name is looked up in the local scopes from innermost outward, then in the current module, then in the global scope.
- [ ] Imported modules are never searched. Their items always need a full path.
- [ ] The first scope that declares the name wins, together with all its overloads. Declarations of the same name in outer scopes are hidden, not merged: a module function `say(i32)` hides the global `say(str)`, so use a distinct name or qualify the module item.
- [ ] An unresolved name is a compile error.

## Global scope

- [ ] All global-scope files, the listed ones and `runtime.xe`, share one namespace: the **global scope**.
- [ ] A `pub` declaration in a global-scope file is visible, without an import, in every module and every global-scope file.
- [ ] A declaration without `pub` is private to its file.
- [ ] A global-scope file may have imports. They apply only to that file.
- [ ] Two global-scope files may declare `pub` functions with the same name; together they form one overload set, and identical signatures are an error. Any other duplicate name (types, constants, or a function and a type) is an error.
- [ ] A global-scope file may contain anything a module can: functions, types, `impl` blocks, statics and constants.
- [ ] Example. `libs/utils.xe` has no `module` line:

  ```xenon
  pub func say(str :: s) {
      println(s);
  }
  ```

  A listed module uses it:

  ```xenon
  module main;

  func main() -> i32 {
      say("Ping");     // ordinary lookup reaches the global scope
      say("Pong");     // global-scope lookup is implicit
      return 0;
  }
  ```

## Visibility

- [ ] Everything is private to its module by default. `pub` applies to functions, types, fields, `impl` members, statics and constants.
- [ ] Modules have no visibility of their own.
- [ ] An item of another module is accessible if it is `pub` and its module is imported. Members of a type's own `impl` are the exception: they are reachable through a value of the type (see [Types › `impl`](types.md)).
- [ ] A `pub` declaration may not expose a private type: `pub func f() -> %Secret`, a `pub` field of type `%Secret`, and `pub const %Secret :: $X` are errors when `%Secret` is not `pub`.

## Constructors that protect invariants

- [ ] A type with a private field can only be built by a struct literal inside its own module. A `pub static func` constructor is then the only way in, so it can enforce the type's invariants:

  ```xenon
  module verification.age;

  pub type %Age {
      u8 :: years;   // private
  }

  impl %Age {
      pub static func init(u8 :: years) -> %Age {
          return %Age { years: years > 150 ? 150 : years };
      }

      pub func value(&self) -> u8 {
          return self%years;
      }
  }
  ```

  In another module, `verification.age.%Age.init(42)` is valid and `verification.age.%Age { years: 200 }` is a compile error.
