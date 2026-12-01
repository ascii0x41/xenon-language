# Types

- [ ] `type` declarations: `type %Name { [pub] T :: field; ... }`
  - User-defined type names carry the `%` sigil.
  - Nominal: two types with identical fields are still distinct.
  - Struct literals name their fields, so declaration order does not affect literal syntax. The memory layout (field order, padding) is unspecified, and the compiler may reorder fields. `$[layout("C")]` fixes the layout (see [Attributes](attributes.md)).
  - Fields and `impl` members share one namespace per type: a method, static function, static binding or constant may not have the same name as a field. It is a redeclaration error.
  - No direct self-containment: `%Node` cannot contain a `%Node` or a `[N]%Node`. Recursion through a raw pointer (`*%Node`) is allowed.
  - Empty types are allowed (`type %Empty {}`) and have size 0. Pointer arithmetic on a pointer to a zero-sized type is a compile error.
  - Fields are private to the module by default; `pub` exposes them.
  - Construction: see Literals › Struct literals.

- [ ] Arrays `[N]T`
  - The length comes first, so the type reads left to right and matches indexing: `[2][3]f64` is 2 rows of 3, and `a[i][j]` has `i < 2` and `j < 3`.
  - `N` is a constant expression of integer type with value at least 1. The length is part of the type.
  - Elements are contiguous with no padding between them: `$sizeof([N]T)` is `N * $sizeof(T)`. Multi-dimensional arrays are therefore row-major (the last index varies fastest), unlike Fortran.
  - Indexing is bounds-checked (see [Expressions › Postfix](expressions.md)).
  - Assigning or passing an array copies it. Pass `&[N]T` to avoid the copy.
  - Arrays have no `==`.
  - A function cannot accept arrays of different lengths. Slices are planned for v0.2.

- [ ] Type identity
  - Two types are the same if they are the same primitive, the same `type` declaration, or the same constructor with identical components (`[N]T`, `&T`, `&mut T`, `*T`, `*mut T`).

- [ ] Copy semantics
  - Every type is copyable in v0.1. Assignment, argument passing and `return` copy.
  - Move-only types and destructors are deferred.

- [ ] `impl %Type { ... }`
  - Inherent only; no traits.
  - Only for user-defined (`%`) types. There is no `impl` on primitive types, and there will not be: built-in types have only the members the language defines (such as `s%length()`), so no library can add to them or collide over their names. Free functions with overloads (as in `runtime.xe`) and intrinsics (such as `$max(T)`) cover the need.
  - Contains methods, static functions, static bindings and constants. Each member declares its own visibility.
  - A type may have several `impl` blocks.
  - An `impl` in the type's own module has full access to the type.
  - An `impl` in any other module (an **extension impl**):
    - can access only the type's `pub` fields and members, so it can only build the type with a struct literal if every field is `pub`
    - adds members that are visible only in modules that import the extension's module (and in that module itself)
    - may not add a member whose name already exists in an `impl` of the type from a different module. Overload sets never span modules, so importing a module can never change which overload an existing call selects.
  - To name the type, an extension's module must import the type's module. Import cycles are errors, so the type's own module can never see an extension.
  - Members of the type's own `impl` are reachable through a value of the type wherever that value is, subject to `pub`, without importing the type's module.

- [ ] Methods
  - Receiver forms: `self`, `mut self`, `&self`, `&mut self`. `*self` is not supported.
  - Called as `v%name(args)`. A `&self` or `&mut self` receiver is borrowed automatically. This is the only place a reference is created without `$ref`.
  - Overloading by receiver:
    - `&self` and `&mut self` are distinct signatures and may be overloaded.
    - Mixing by-value (`self`, `mut self`) and reference (`&self`, `&mut self`) receivers under one method name on a type is an error, whatever the other parameters are. Several by-value overloads may coexist if their other parameters differ.
    - `mut` on `self` is not part of the signature, as for ordinary parameters.
  - Choosing a receiver overload for a place receiver:
    - A mutable place tries the `&mut self` candidates first. If none is viable for the arguments, it falls back to `&self`.
    - An immutable place can only use `&self` among the reference receivers.
    - The first tier with a viable candidate wins. Within it, the overloading rules (see [Functions](functions.md)) apply to the remaining arguments. Receiver form is never traded off against argument conversions.
    - A receiver that is already a reference passes through unchanged, so `$ref(v)%get()` forces `&self` on a mutable `v`.
    - "Mutable place" has the meaning given in Memory › Places. Adding or removing `mut` on a binding can change which overload runs.
    - By-value overload sets need no tier: they copy the receiver.
  - A temporary receiver is an immutable place and lives until the end of the enclosing statement.

- [ ] Static functions
  - `[pub] static func name(...)` inside an `impl`. Called as `%Type.name(...)`. Calling one through a value (`p%origin()`) is an error.
  - A function in an `impl` with neither a receiver nor `static` is an error, and so is `static` combined with a receiver.
