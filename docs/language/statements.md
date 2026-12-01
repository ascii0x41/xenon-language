# Statements

- [ ] Statement kinds include declarations, expression statements, assignments, increment/decrement statements, blocks, `if`, `while`, both `do` loops, `$if`, `return`, `break` and `continue`.
- [ ] There is no `for` in v0.1 (it needs iterators; planned for v0.2).
- [ ] Blocks and `if` are statements, never values. `let auto :: x = if ...` is an error; use `?:` for a conditional value.
- [ ] `while condition { ... }` tests the condition before each iteration.
- [ ] `do { ... } while condition;` executes the body before testing the condition.
- [ ] Count-controlled loops use `do type :: name in range(...) { ... }`; `type` may be `auto`, and `_` may be used for an unused loop variable. `range(...)` is an ordinary function call.
- [ ] Compile-time conditionals use `$if condition { ... }`, followed optionally by `$else $if condition { ... }` branches and a final `$else { ... }`. They are allowed at item, statement, struct-body and impl-body level. Their conditions must be compile-time evaluable.
- [ ] Doc comments and attributes do not attach to `$if` blocks, parameters or statements. Attributes attach only to items, struct fields and methods.

- [ ] Blocks
  - `{ ... }` introduces a scope. A block has no value.
  - A binding is visible from its declaration to the end of its block.
  - A binding may shadow one from an enclosing scope. The outer binding is unchanged and visible again after the block. Declaring the same name twice in one scope is an error.
  - Parameters belong to the outermost scope of the function body, so a `let` with a parameter's name in that scope is a redeclaration error.

- [ ] Expression statements
  - `expr;` evaluates the expression and discards its value.
  - It must be a call (function, method or intrinsic). Any other expression statement, such as `a + b;` or `x;`, is a compile error because it has no effect.
  - A `void` call is valid here and nowhere that needs a value.
  - `_` is only a binding name. `_ = f();` and `_` in an expression are errors.

- [ ] `if` / `else if` / `else`
  - The condition must be `bool`. Braces are always required.
  - A struct or typed array literal in an `if`, `while` or `$if` condition must be parenthesized so `{` is not confused with the body.

- [ ] `while`
  - The condition must be `bool` and is evaluated before every iteration. Braces are required. No `else`.

- [ ] `do` loops
  - `do { ... } while condition;` tests after each iteration. The trailing semicolon is required.
  - `do type :: i in range(start, stop, step) { ... }` is count-controlled; `type` may be `auto`. The loop variable is declared like other bindings and may be `_` if unused.
  - There is no `loop` keyword. The token after `do` selects the form: `{` starts do-while; otherwise a type or `auto` starts the count-controlled loop.

- [ ] `$if`
  - Compile-time conditionals have the same branch shape as runtime `if`, but select branches during compilation.
  - Allowed at item, statement, struct-body and impl-body level. Not allowed on parameters, and doc comments or attributes cannot attach to a `$if` block.

- [ ] Increment and decrement
  - `++place;`, `--place;`, `place++;` and `place--;` are statements. The target must be a mutable place.
  - They are not expressions, so `a[i++] = i` is invalid.

- [ ] `break` / `continue`
  - Apply to the innermost loop. No labels in v0.1. Using either outside a loop is an error.

- [ ] `return`
  - `return expr;` requires `expr` to convert implicitly to the return type.
  - `return;` is allowed only in `void` functions.
  - `return` inside a `$[noreturn]` function is an error.

- [ ] Termination (used by return-path checking and definite assignment)
  - A statement **terminates** if it is:
    - a `return`
    - a call to a `$[noreturn]` function
    - a block (including an `unsafe` block) containing a terminating statement
    - an `if` / `else if` / `else` chain that has an `else` and where every branch terminates
    - a `while` whose condition is the literal `true` and whose body contains no `break` for that loop
  - The body of a non-`void` function must terminate, otherwise it is a compile error.
  - The body of a `$[noreturn]` function must terminate and must not contain `return`.
  - Statements after a terminating statement in the same block produce an "unreachable code" warning.
