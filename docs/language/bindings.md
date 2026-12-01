# Bindings

- [ ] `let`
  - `let [mut] T :: name [= expr];` or `let [mut] auto :: name = expr;`. Only inside functions.
  - With `auto`, the initializer is required and gives the binding its type. Literal defaults apply (`i32`, `f64`, `rune`).
  - With an explicit type, the initializer must convert implicitly to it.
  - A binding without an initializer must be `mut`: `let mut i32 :: x;` is valid, `let i32 :: y;` is an error.
  - Reference and pointer bindings must be initialised at declaration.

- [ ] Mutability
  - Bindings are immutable by default. `mut` is a property of the binding, not of the value or the type.
  - A mutable binding may be assigned, passed to `$ref(mut ...)` or `$ptr(mut ...)`, and used as the receiver of a `&mut self` method.
  - Fields and elements follow the mutability of the place that contains them (see [Memory › Places](memory.md#places)).
  - `&mut T` parameters are subject to the aliasing rule (see [Memory › Aliasing](memory.md#aliasing)).

- [ ] Definite assignment
  - Reading a binding that is not definitely assigned is a compile error.
  - A read is any use as a value, a compound assignment, or `$ref` / `$ptr` of the binding. A plain assignment `x = e;` is not a read.
  - A binding is definitely assigned:
    - after a `let` with an initializer, or after `x = e;`
    - after an `if` chain that has an `else`, if it is definitely assigned at the end of every branch that does not terminate. Without an `else`, only if it was assigned before the `if`.
    - after a `while`, if it was assigned before the loop. For `while true`, if it is assigned at every `break`.
  - In unreachable code every binding counts as assigned.
  - A binding must be assigned as a whole before any field or element is written. Use a named struct literal for struct values.

- [ ] `static`
  - `[pub] static let [mut] T :: name = expr;`, inside `impl` blocks only.
  - One instance for the whole program (static storage duration). Accessed as `%Type.name`.
  - The initializer must be a constant expression (see [`const`](bindings.md)). It is evaluated at compile time; there is no lazy first-access evaluation.
  - A static is a place. It is mutable only if declared `static let mut`.

- [ ] `const`
  - `[pub] const T :: $NAME = expr;`. The name is `$` followed by an upper-case letter.
  - Allowed wherever a declaration is allowed:
    - at module level (and in global-scope files): named `$NAME` inside the module, `path.$NAME` from another module
    - inside an `impl` block: named `%Type.$NAME`
    - inside a function body: visible from the declaration to the end of the block, like `let`
  - The type must be written explicitly; `auto` is not allowed. A reference type is not allowed.
  - There are no untyped constants: a constant always has its declared type, and follows the normal conversion rules wherever it is used. `let f32 :: x = $NaN;` is an error because `$NaN` is `f64`; use `$NaN32`.
  - The initializer must be a constant expression (below). A constant is a value, not a place. `const mut` is an error.
  - Constants may be used before their declaration in the same scope (except inside function bodies). A cycle between constants is an error.

- [ ] Constant expressions
  - Used for `const` and `static` initializers and array lengths. Evaluated at compile time.
  - A constant expression is one of:
    - a literal, or a constant
    - a unary, binary or ternary operator applied to constant expressions, except `float ** float`
    - `$cast`, `$saturate`, `$truncate`, `$bitcast`, `$sizeof` or `$alignof` with constant operands
    - a struct literal whose field values are constant expressions
  - Not constant expressions: function and method calls, variables, statics (even immutable ones), `$ref`, `$ptr`, pointer dereference, and volatile access.
  - Evaluation follows run-time semantics exactly, with two differences:
    - Anything that would panic at run time is a compile error, in every build mode. In particular, integer overflow is always an error, never wrapping, so a constant's value never depends on the build mode.
    - `&&`, `||` and `?:` evaluate only the operand they select, so a panic in an unselected branch is not an error.
  - Float operations use IEEE 754 exactly as at run time (same rounding, no FMA, no flushing), so a constant has the same value as the equivalent run-time computation.
  - A NaN produced during constant evaluation is the positive canonical quiet NaN (`0x7FC00000` for `f32`, `0x7FF8000000000000` for `f64`). The sign and payload of a run-time NaN are target-defined.
