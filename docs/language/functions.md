# Functions

- [ ] `[pub] func name(params) [-> T] { body }`, at module level. Members of `impl` blocks: see Types. There are no nested functions.
  - Parameters: `[mut] T :: (name | wildcard)`. Immutable by default. A `mut` parameter is a local copy and never affects the caller.
  - No return type means `void`. `-> void` is equivalent.
  - `pub` makes the function visible to other modules.

- [ ] Parameter passing
  - By value (a copy). References and pointers are copied as values and share their referent.
  - Callers always write `$ref(...)`, `$ref(mut ...)` or `$ptr(...)` explicitly. A method receiver is the only exception.
  - The number of arguments must match. No default arguments and no variadics.
  - The calling convention between Xenon functions is unspecified. The compiler may pass a small struct field by field in registers and a large one through a hidden pointer. The observable behaviour is always a copy. `extern` functions use the C ABI (see [Foreign functions](foreign-functions.md)).
  - Passing a value larger than a threshold by value (including a `self` receiver and arrays) produces a warning suggesting `&T`. The default threshold is `16 * $sizeof(usize)` bytes (128 on a 64-bit target, 64 on a 32-bit one), configurable in `xenon.toml`. Returning a large value does not warn.

- [ ] Recursion and mutual recursion are allowed. Tail calls are not guaranteed to be optimised. There is no stack-overflow detection in v0.1.

- [ ] Functions may carry the attributes `$[noreturn]` and, on `extern` functions, `$[link_name("...")]` (see [Attributes](attributes.md)).

- [ ] Overloading
  - A signature is the name plus the parameter types, plus the owning type and receiver form for `impl` members. The return type and parameter `mut` are not part of it.
  - `&T`, `&mut T`, `*T` and `*mut T` are distinct types for overloading.
  - `extern` functions cannot be overloaded (each is one linker symbol).
  - Resolution:
    1. **Viable candidates:** same name (and owning type), same number of parameters, and every argument converts to its parameter using only implicit conversions (see [Primitives](primitives.md) and [Memory](memory.md)).
    2. **Literals:** an unsuffixed literal (including `-literal`) may take a candidate parameter's type when the Literals rules allow it. That counts as an exact match. A candidate whose parameter the literal cannot take is not viable.
    3. **Conversion rank, per argument:** exact is best. A widening is ranked by its number of width doublings (`u8 -> u16` is 1, `u8 -> u32` is 2, `f32 -> f64` is 1); fewer is better. A widening to `usize` or `isize` is incomparable with a widening to any other type, because its width depends on the target; exact still beats it. All other implicit conversions (`char -> rune`, `&mut T -> &T`, `*mut T -> *T`, `*T -> *void`, `nullptr` to a pointer) rank below exact.
    4. **Dominance, not scoring:** candidate A beats B if A's conversion is no worse than B's for every argument and strictly better for at least one. The chosen candidate must beat every other viable candidate. Ranks are never added up.
    5. **Ties are ambiguous:** if no candidate beats all the others, it is an ambiguity error. Declaration order is never used.
    6. **Defaulting last:** only when step 5 is ambiguous and the tied candidates give unsuffixed literals different types, keep the tied candidates in which every unsuffixed literal has its default type (`i32`, `f64`, `rune`). An unsuffixed integer literal that every tied candidate gives a float type defaults to `f64` instead of `i32`. If exactly one candidate remains, it is chosen; otherwise it is an ambiguity error.
  - Examples (signatures abbreviated to parameter types):
    - `add(1, 2)` with only `add(u8, u8)`: valid; the literals become `u8`.
    - `add(1, 2)` with `add(i32, i32)` and `add(u8, u8)`: tie; defaulting picks `i32`.
    - `add(1, 2)` with `add(u8, u8)` and `add(u16, u16)`: ambiguous. Write `1u8`.
    - `add(300, 1)` with `add(u8, u8)` and `add(u16, u16)`: only `u16` can take `300`, so it is chosen.
    - `f(1.5)` with `f(f32)` and `f(f64)`: tie; defaulting picks `f64`.
    - `sqrt(2)` with `sqrt(f32)` and `sqrt(f64)`: tie; the literal can only be a float here, so defaulting picks `f64`.
    - `g(2)` with `g(i64)` and `g(f64)`: tie; the literal could be an integer, so it defaults to `i32`, which neither takes. Ambiguous: write `2i64` or `2.0`.
    - `f(x)` with `x` of type `u8` and overloads `f(u16)`, `f(u32)`: picks `f(u16)`.
    - `f(a, b)` with `a`, `b` of type `u8` and overloads `f(u8, u32)`, `f(u32, u8)`: neither beats the other, so it is ambiguous.
  - Method calls apply the receiver rule (see [Types › Methods](types.md)) first, then these rules to the remaining arguments.

- [ ] Required functions
  - The language does not require `main`. The selected environment's `required_functions` list names the functions a program must define, with their signatures. An omitted return type means `void`.
  - The hosted `xenon` environment on POSIX targets requires `main.main(usize, **u8) -> i32 | void`:
    - the argument count, and a pointer to the first of that many arguments
    - each argument is the operating system's own NUL-terminated byte string, unchanged. No encoding is guaranteed, so arguments are not `str`. Reading them requires `unsafe`.
    - the return value is the process exit code. A `void` `main` exits with code 0.
  - On Windows targets, the `xenon` environment requires `main.main() -> i32 | void`. Programs receive no arguments on Windows in v0.1.
  - The illustrative `caesium` environment would require `main.setup()` and `main.loop()`.
  - An entry is the widest signature the environment calls. A program may omit trailing parameters, so `main()`, `main(usize)` and `main(usize, **u8)` all satisfy the `xenon` entry. Parameters may not be retyped, reordered or added. The return type must be one the entry lists.
  - See Compiler Toolchain › Required Functions.
