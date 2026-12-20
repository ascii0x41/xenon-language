# Xenon Language Reference (draft)

## Overview

- Xenon is a modern, high-performance programming language for scientific computing, numerical engineering, embedded systems and hardware-oriented software.
- Design principles: explicit over implicit; predictable numerics; fail loudly at compile time.
- Non-goals: source compatibility with other languages, transpilation, a garbage-collected runtime, relaxed floating-point modes.
  - There is no "fast-math" mode, compiler flag or attribute, and there never will be. No build setting may permit reassociation, implicit contraction, flushing of subnormals, or ignoring NaN, infinity or signed zero. The same source gives the same bits on every target, at every optimisation level, in every build mode.
- Mental model: a program is a set of modules, one `.xe` file per module. Execution begins at a function the selected environment requires (`main.main` in the `hosted` environment, the only one in v0.1). The target selects the environment (see Compiler Toolchain).

---

## Primitives

- [ ] Integers: `i8 i16 i32 i64`, `u8 u16 u32 u64`, `isize`, `usize`
  - Signed integers use two's complement.
  - `usize` (unsigned) and `isize` (signed) are pointer-width on the target and at least 16 bits wide. Each is a distinct type from every fixed-width integer, even when the widths match.
  - `i128` and `u128` are planned, not in v0.1.

- [ ] Floats: `f32 f64` (IEEE 754 binary32 / binary64)
  - Every operation is rounded to its own type, round-to-nearest-ties-to-even. No extended intermediate precision, no implicit fused multiply-add, no reassociation, no flushing of subnormals to zero.
  - Division by zero and invalid operations follow IEEE 754 (±inf, NaN) and do not panic.
  - `-0.0` and `0.0` are distinct values that compare equal under `==`. NaN compares unequal to everything, including itself.
  - There are no NaN or infinity literals. They are written as constant expressions, which follow IEEE 754: `const f64 :: $Inf = 1.0 / 0.0;`, `const f64 :: $NaN = 0.0 / 0.0;` (see Bindings › Constant expressions). The runtime provides these (see Runtime).
  - Floating-point exceptions: the program always runs in IEEE 754's default mode. Exceptions (invalid, division by zero, overflow, underflow, inexact) never trap and never panic. v0.1 gives no access to the status flags, and their state is unspecified.
  - NaN encoding follows IEEE 754-2008: the top mantissa bit set means quiet.
  - Signalling NaNs are supported only as bit patterns:
    - No literal, constant or language operation produces one. They can only arrive through `$bitcast` or foreign code.
    - They behave like any other NaN in comparisons and in `is_nan`.
    - Arithmetic and `$cast` on a signalling NaN produce a quiet NaN.
    - Copying, `$bitcast`, unary `-` (which flips only the sign bit) and the runtime's `abs` preserve the bits exactly, including a signalling NaN.
  - `f128` is planned, not in v0.1.

- [ ] Sizes
  - `i8`, `u8`, `char`, `bool`: 1 byte. `i16`, `u16`: 2. `i32`, `u32`, `f32`, `rune`: 4. `i64`, `u64`, `f64`: 8.
  - `isize`, `usize`, references and raw pointers: one pointer-sized word. `str`: two words.
  - Alignment is target-defined and never exceeds the size.
  - `$sizeof(T)` and `$alignof(T)` give the size and alignment in bytes as compile-time `usize` constants.

- [ ] Limits (intrinsics; each is a constant expression of type `T`)
  - `$min(T)`, `$max(T)` for every integer type: the smallest and largest value. `$min(i8)` is `-128`, `$max(u64)` is `0xFFFF_FFFF_FFFF_FFFF`.
  - `$min(T)`, `$max(T)` for `f32` and `f64`: the most negative and most positive finite values. `$min(f64)` is `-$max(f64)`, not the smallest positive value (unlike C's `DBL_MIN`).
  - `$tiny(T)`: the smallest positive normal value (`f32`, `f64`).
  - `$epsilon(T)`: the gap between `1.0` and the next representable value (`f32`, `f64`).
  - These replace associated constants on primitive types, which do not exist: there is no `impl` on primitive types (see Types › `impl`).

- [ ] Implicit conversions: the complete list, where they apply, and how operand types are combined are in Conversions. Arithmetic does not promote: `u8 + u8` has type `u8`.

- [ ] Literals: see Literals. With no expected type, integer literals are `i32`, float literals are `f64` and character literals are `rune`.

- [ ] Integer arithmetic
  - Overflow, including `$min(iN) / -1`, is a program error. Debug builds panic. Release builds wrap (two's complement). A program whose result depends on release-mode wrapping is incorrect; use `$truncate` where wrapping is intended.
  - Division truncates toward zero. The runtime functions `mod` and `modulo` provide remainders with the dividend/divisor sign rules (see Expressions).
  - Integer division and remainder by zero panic in every build mode.

- [ ] Explicit conversions
  - `$cast(T, x)`: value-preserving conversion. Panics in every build mode if the value is not representable.
  - `$saturate(T, x)`: value conversion that clamps to the target's range. NaN converts to 0.
  - `$truncate(T, x)`: integer conversion modulo 2^bits(T). Never panics.
  - `$bitcast(T, x)`: reinterprets bits. Sizes must match. Neither side may be `usize`, `isize` or a pointer; the target may not be `bool`, `char` or `rune`.
  - `$cast` also converts between pointers and `usize`, and between pointer types (see Conversions › Pointers).
  - If `x` is a constant expression, a cast that would panic is a compile error.
  - Intrinsic names start with a lower-case letter and are reserved. Constant names start with an upper-case letter, so the two never collide.
  - (Full conversion rules: see Conversions.)

- [ ] `str`
  - Immutable view of valid UTF-8 bytes. Does not own its bytes. Not NUL-terminated.
  - Never null. The empty string has a non-null pointer.
  - Conceptually two words (a byte pointer and a `usize` length). The layout is not observable by programs.
  - In v0.1 the only source is a string literal (read-only static data), so a `str` never dangles. Literals are checked for valid UTF-8 at compile time.
  - `s%length()` returns the length in bytes as `usize`.
  - `==` / `!=` compare bytes (no Unicode normalisation). No ordering.
  - `s[i]` returns the `i`-th byte as `u8`. Out-of-bounds indexing panics in every build mode.
  - `s%substr(start, length)` takes byte offsets and returns `str`. It panics if the range is out of bounds or if either end falls inside a multi-byte character.
  - No concatenation, no allocation. `String` is planned as a stdlib type.

- [ ] `char`
  - An ASCII character (0–127), stored in one byte.
  - Not an integer: no arithmetic. Ordered by code point.
  - Converts implicitly to `rune` (same code point).

- [ ] `rune`
  - A Unicode scalar value: U+0000 to U+10FFFF, excluding surrogates (U+D800–U+DFFF). 32 bits.
  - Not an integer: no arithmetic, no implicit conversion. Ordered by code point.
  - The default type of a character literal with no expected type.
  - No operation can produce an invalid `rune`.

- [ ] `bool`
  - `true` or `false`. One byte, bit pattern 0 or 1.
  - Not ordered. No arithmetic. No truthiness: conditions must have type `bool`.

- [ ] `nulltype`
  - The type of `nullptr`, its only value.
  - Converts implicitly to any pointer type, never to a reference. A pointer never converts to `nulltype`.
  - `nullptr` with no constraining pointer context is a compile error.
  - Cannot be dereferenced.

- [ ] `void`
  - The return type of a function that returns without a value. Omitting `-> T` means `-> void`.
  - Not allowed as the type of a variable, field, array element or parameter, nor in value position.
  - May be the pointee of a raw pointer (`*void`, `*mut void`); see Memory › Opaque pointers. `&void` is not a valid type.
  - A function that never returns is marked `$[noreturn]`. A call to it counts as terminating in return-path analysis (see Statements).

---

## Literals

- [ ] Untyped literals
  - A literal without a suffix starts with a provisional type: `{integer}`, `{float}` or `{character}`. The provisional type is resolved from the expected type: the declared type in `let`, a parameter type, the return type, the other operand of a binary operator, an array's element type or a struct field's type.
    - `{integer}` becomes any integer type, or any float type if the value is exactly representable in it (`let f64 :: x = 1;`).
    - `{float}` becomes any float type. It never becomes an integer type.
    - `{character}` becomes `char` or `rune`.
  - With no expected type, the defaults are `i32`, `f64` and `rune`. `let auto :: x = 1;` gives `x` the type `i32`.
  - Literals take their type from context before any operator is evaluated, so the same expression can mean different things:

    ```
    let f64  :: h = 1 / 2;   // both literals become f64: 0.5
    let auto :: k = 1 / 2;   // both literals default to i32: 0
    ```

  - Write float values as float literals. `/` with two unsuffixed integer literals that become a float type produces a warning suggesting `1.0 / 2.0`.
  - This leniency is for literals only. A variable of integer type never converts to a float implicitly (see Conversions).
  - Provisional types never escape: after semantic analysis every expression has a concrete type.
  - The value must be representable in the resolved type, otherwise it is a compile error (`let u8 :: x = 300;`).
  - This is a deliberate exception to "explicit over implicit": a literal has no type of its own until its context gives it one.

- [ ] Integer literals
  - Decimal, `0x` (hexadecimal), `0b` (binary), `0o` (octal).
  - The separator `_` is allowed only between digits: `1_000`, `0xFF_FF`. Not `_1`, `1_` or `0x_FF`.
  - Suffixes: `i8 i16 i32 i64 isize u8 u16 u32 u64 usize`, optionally preceded by `_` (`1_u8`). The style guide prefers `1u8`.
  - A suffixed literal has exactly that type and then follows the normal conversion rules, so `let u16 :: x = 1u8;` is valid by widening.
  - Float suffixes are not allowed on integer literals: `1f64` is an error (write `1.0f64`). In hexadecimal `f` is a digit, so `0x1f32` is the integer 0x1F32.
  - Negative values: `-N` is unary minus applied to `N`, and the negated value is range-checked. `-128i8` is valid, `128i8` is an error, and `-1u8` is an error (unary minus on an unsigned type).

- [ ] Float literals
  - Decimal only. Must contain a `.` with digits on both sides, or an exponent: `1.0`, `2.5e-3`, `1e9`. `.5` and `1.` are errors.
  - Suffixes: `f32`, `f64`.
  - The value is rounded to the nearest representable value.
  - A literal outside the type's finite range is a compile error (`1.0e40f32`). A non-zero literal that rounds to zero is a compile error (`1e-50f32`).
  - Arithmetic overflow at run time follows IEEE 754.
  - There are no NaN or infinity literals.

- [ ] Character literals
  - Single quotes containing exactly one Unicode scalar value.
  - Escapes: `\n \t \r \0 \\ \' \" \u{…}` (1–6 hexadecimal digits).
  - Type `char` or `rune` from context; `rune` by default. In a `char` context the value must be at most U+007F, so `let char :: c = 'é';` is an error.
  - Errors: `''`, `'ab'`, a surrogate, a value above U+10FFFF, a bare newline.

- [ ] String literals
  - Double quotes, UTF-8, the same escapes as character literals. The result must be valid UTF-8, so `"\u{D800}"` is an error.
  - Raw strings `r"…"` and `r#"…"#` process no escapes.
  - The type is always `str`.
  - Not a place: `$ref("hello")` is an error.

- [ ] `true`, `false` and `nullptr`.

- [ ] Array literals
  - List form only: `[a, b, c]`. No typed form, no repeat form, no empty literal (zero-length arrays are invalid).
  - With an expected type, the element type comes from it and the element count must match: `let [3]f32 :: a = [1.0, 2.0, 3.0];`.
  - Without one, the elements' provisional types are unified: `[1, 2]` is `[2]i32`, `[1.0, 2.0]` is `[2]f64`, `[1, 2.5]` is `[2]f64`.

- [ ] Struct literals
  - Named: `%Point { x: 1, y: 2 }`, in any order. Positional: `%Point { 1, 2 }`, in declaration order. The two forms cannot be mixed.
  - There is no shorthand: `%Point { x, y }` is positional.
  - Every field must be initialised exactly once. A missing field is a compile error.
  - Only fields accessible from the current module may be initialised. A type with any private field can therefore only be built in its own module; elsewhere, use a public constructor such as `%Age.init(42)`.
  - `T { … }` is for struct types only: `usize { 42 }` is an error. Write `42usize` or `$cast(usize, x)`.

- [ ] TODO: semantic-analysis checklist for literals (from `literals.md` §10).

---

## Memory

### Places

- [ ] A **place** is an expression that denotes a memory location:
  - a variable or parameter
  - a field of a place (`a%b`)
  - an element of an array place (`a[i]`)
  - a dereferenced raw pointer (`*p`) or an indexed raw pointer (`p[i]`)
  - a reference, which as a place denotes its referent
- [ ] Variables and parameters are immutable by default. A parameter is declared `[ "mut" ] type "::" (name | wildcard)`, e.g. `func scale(mut f64 :: x, f64 :: k)`. A `mut` parameter is the callee's own copy: changing it does not affect the caller. A parameter of reference type cannot be `mut`.
- [ ] A place is **mutable** if:
  - it is a variable or parameter declared `mut`
  - it is a field or element of a mutable place, or is reached through a `&mut T`
  - it is `*p` or `p[i]` where `p` has type `*mut T` (whether or not `p` itself is mutable)
- [ ] Literals, temporaries and arithmetic results are not places.

### References and pointers

- [ ] Four distinct types: `&T`, `&mut T` (references) and `*T`, `*mut T` (raw pointers).
- [ ] Creation (special forms; the operand is a place, not a value):
  - `$ref(x)` → `&T`; `$ref(mut x)` → `&mut T`, which requires a mutable place.
  - `$ptr(x)` → `*T`; `$ptr(mut x)` → `*mut T`, which requires a mutable place.
  - `$ref(1)`, `$ref(a + b)` and `$ref("hi")` are compile errors.
  - A `$ref(...)` expression may appear only where a reference type is expected. `r = $ref(y)` and `x + $ref(x)` are compile errors.
  - `$ptr` is a separate operation, not shorthand for `$ref`.

- [ ] References
  - One pointer-sized word. Never null. Must be initialised at declaration; cannot be `nullptr`.
  - **Reading:** wherever a value of type `T` is expected, an expression of type `&T` or `&mut T` reads its referent. Field access and method calls through a reference reach the referent.
  - **Writing:** assigning to a `&mut T`, including compound assignment, writes the referent. Assigning to a `&T` is a compile error.
  - **Copying:** wherever a reference type is expected, a reference expression copies the reference, and both copies refer to the same location. `let auto :: r2 = r;` gives `r2` the type of `r`. This also covers argument passing and `return`.
  - **No rebinding:** `r = x` writes through `r`. A reference binding cannot be declared `mut`.
  - **No nested references:** `&&T` is not a valid type. `$ref(r)`, where `r` is a reference, has type `&T` and is a copy of `r`. `$ptr(r)` points at the referent.
  - **No implicit borrowing:** passing a `T` where `&T` is expected is a compile error; write `$ref(x)`. The one exception is a method receiver (`&self`, `&mut self`), which is borrowed automatically. A temporary receiver lives until the end of the enclosing statement.
  - Lifetimes are not checked in v0.1.

- [ ] Raw pointers
  - May be null, dangling or misaligned only if built that way (see Pointer conversions). No automatic dereference: write `*p`.
  - `*p` is a place, mutable only when `p` has type `*mut T`. Every `*p` requires `unsafe`.
  - Postfix operators bind tighter than `*`: write `(*p)%x` for a field of the pointee.
  - Dereferencing a null pointer panics in every build mode, including inside `unsafe`. Dereferencing a dangling or out-of-bounds pointer is undefined behaviour.
  - `**T` is valid. Each layer needs its own `*`.
  - `$ref(*p)` is the explicit way to obtain a reference from a pointer.

### Pointer arithmetic

- [ ] Defined on `*T` and `*mut T`. The result has the same type as the pointer operand.
  - `p + n`, `p - n`, `p += n`, `p -= n`, where `n` is `usize` or `isize`. Moves the address by `n * $sizeof(T)` bytes.
  - `p - q`, where `p` and `q` have the same pointee type, gives an `isize`: the byte distance divided by `$sizeof(T)`. Panics if the byte distance is not a multiple of `$sizeof(T)`.
  - `== != < <= > >=` compare addresses. Both operands must have the same pointee type.
  - `p[i]`, where `i` is `usize` or `isize`, means `*(p + i)`. It requires `unsafe` and is not bounds-checked.
- [ ] Arithmetic is plain address arithmetic: computing any address is defined, and validity matters only when the pointer is dereferenced. Overflow of the address computation follows the integer overflow rules (panic in debug builds, wrap in release builds).
- [ ] Pointer arithmetic does not require `unsafe`. Dereferencing the result does.

### Pointer conversions

- [ ] Casts between pointers, and between pointers and `usize`, are defined in Conversions › Pointers. Constants may have pointer types:

  ```
  const *mut u32 :: $UART_DATA = $cast(*mut u32, 0x4000_C000);
  ```

### Opaque pointers

- [ ] `*void` and `*mut void` point at memory of unknown type, for FFI and untyped buffers.
  - Cannot be dereferenced, indexed or used in arithmetic. `$sizeof(void)` is a compile error.
  - Implicit: `*T -> *void`, `*mut T -> *mut void` and `*mut T -> *void` (see Conversions › Implicit conversions).
  - Back to a typed pointer only with `$cast(*T, p)` or `$cast(*mut T, p)`, which checks alignment. `$cast(*mut T, p)` needs `p` to be a `*mut void`: mutability is never gained (see Conversions › Pointers).
  - Comparison and `$cast(usize, p)` work as for other pointers.

### Volatile access

- [ ] `$volatile_read(p)` reads a `T` through `p: *T` or `*mut T`. `$volatile_write(p, v)` writes `v: T` through `p: *mut T`.
  - `T` must be a primitive numeric type.
  - Each call performs exactly one access of `$sizeof(T)` bytes. Volatile accesses are never removed, merged or duplicated, and stay in program order relative to each other.
  - They are not atomic and are not memory barriers. They have no ordering guarantee relative to non-volatile accesses or to other cores.
  - Both require `unsafe`. A null `p` panics.
  - A plain `*p = v` is also valid, but the compiler may remove, merge or reorder ordinary accesses. Use volatile access for memory-mapped hardware.

  ```
  func send(u8 :: byte) {
      unsafe {
          $volatile_write($UART_DATA, byte);
      }
  }
  ```

### Unsafe

- [ ] The statement grammar represents an unsafe block as `unsafe block`:

  ```xenon
  unsafe {
      // unsafe operations
  }
  ```

  This syntax does not implement semantic memory-safety checking; that is a future compiler stage.
- [ ] These operations are intended to require an unsafe block:
  - dereferencing a raw pointer (`*p`, `p[i]`), including `$ref(*p)` and `$ptr(*p)`
  - `$volatile_read` and `$volatile_write`
  - calling an `unsafe func` or an `extern` function (see Foreign functions)
- [ ] Creating pointers, pointer arithmetic, pointer comparison and pointer conversions do not require `unsafe`.
- [ ] An `unsafe` block is an ordinary block: it introduces a scope.
- [ ] `unsafe` disables no checks. Bounds checks, overflow checks, null-dereference checks and cast checks all still apply.
- [ ] The separate `unsafe func` declaration form is not established by the 0.1.3 EBNF and must not be assumed until decided separately.
- [ ] The body of an ordinary function is not implicitly unsafe: unsafe operations inside it still require an `unsafe` block.
- [ ] An `unsafe` block that contains no unsafe operation produces a warning.

### Aliasing

- [ ] Within a call, the location a `&mut T` parameter refers to is not accessed through any other reference parameter of that call. Two locations overlap if they are the same, or one contains the other (`a` and `a%x`).
  - The compiler relies on this for optimisation in every build mode.
  - Passing overlapping places in one call where at least one is `$ref(mut ...)` is a compile error when the compiler can see it, and undefined behaviour otherwise.
  - Raw pointers are exempt: a `*mut T` may alias anything.

### Implicit conversions

- [ ] The implicit conversions of references and pointers, and the rule that a conversion may give up a capability but never gain one, are in Conversions › Implicit conversions.

### Null

- [ ] Each target defines a null address (`null_address` in its target definition; see Compiler Toolchain › Targets). A null pointer holds that address, and `$cast(usize, p)` of a null pointer returns it. On x86-64 Linux it is `0`.
- [ ] Memory at the null address cannot be accessed through a pointer: dereferencing a null pointer always panics.
- [ ] `p == nullptr` and `p != nullptr` are valid for any raw pointer `p`.
- [ ] `nullptr == nullptr` is a compile error (no pointer context; see `nulltype`).

### Fields and return values

- [ ] Struct fields and return values may be references or pointers. The referent must outlive whatever holds it; v0.1 does not check this.

### Memory safety in v0.1

- [ ] Raw pointer dereferences are confined to `unsafe` blocks.
- [ ] Safe code is not yet fully memory-safe: dangling references and aliasing violations are undefined behaviour and are not checked in v0.1.
- [ ] Memory-related checks that are always on, in every build mode and inside `unsafe`: array and `str` bounds checks, null-pointer dereference, pointer alignment in `$cast`.
- [ ] Planned for v0.2: lifetime and dangling-reference detection, and checking of the aliasing rule.

---

## Conversions

- [ ] A conversion turns a value of one type into a value of another type. There are two kinds:
  - **implicit** conversions, which the compiler inserts. The list in this section is complete.
  - **explicit** conversions, which the programmer writes with `$cast`, `$saturate`, `$truncate` or `$bitcast`.
- [ ] A value never changes type in any other way. There is no integer promotion (`u8 + u8` has type `u8`), no conversion between numbers and `bool`, and no conversion of aggregates (`type`, arrays, `str`).

### Implicit conversions

- [ ] Where they apply: initialisation, assignment, argument passing, `return`, the elements of array and struct literals, the operands of binary operators, and the branches of `?:`. Wherever a value of type `T` is expected, a value of type `S` is accepted if `S` is `T`, or if `S -> T` is in the list below.
- [ ] The complete list:

  | Kind | From | To | Notes |
  | --- | --- | --- | --- |
  | Unsigned integers | `uN` | `uM`, where M > N | zero-extends |
  | Signed integers | `iN` | `iM`, where M > N | sign-extends |
  | Size types | `u8`, `u16` | `usize` | valid on every target |
  | | `i8`, `i16` | `isize` | valid on every target |
  | Floats | `f32` | `f64` | exact |
  | Characters | `char` | `rune` | same code point |
  | References | `&mut T` | `&T` | gives up mutability |
  | Pointers | `*mut T` | `*T` | gives up mutability |
  | | `*T` | `*void` | gives up the pointee type |
  | | `*mut T` | `*mut void` | gives up the pointee type |
  | | `*mut T` | `*void` | gives up both |
  | Null | `nulltype` | `*T` or `*mut T` | never a reference |

  `T` may be `void` in the pointer rows, so `*mut void -> *void` is in the list.
- [ ] Nothing else converts implicitly. Among the things that are rejected:
  - narrowing, and a change of signedness even when lossless (`u8 -> i16`)
  - integer to float, and float to integer
  - anything from `usize` or `isize`, whose width depends on the target
  - `rune -> char`, `char` or `rune` to an integer, and `bool` to or from an integer
  - `&T -> &mut T`, `*T -> *mut T` and `*void -> *T`
  - reference to pointer, pointer to reference, `nulltype -> &T`, and pointer to `nulltype`
- [ ] **The capability rule.** A pointer or reference has up to two capabilities: *mutability* (the pointee may be written) and, for pointers, *type* (the compiler knows what the pointee is). An implicit conversion may give up a capability but never gain one:

  ```
  *mut T  ──▶  *T
     │          │
     ▼          ▼
  *mut void ─▶ *void
  ```

  Each arrow gives up one capability, and the diagonal `*mut T -> *void` gives up both. Nothing flows backwards: `*T -> *mut T` would gain mutability, and `*void -> *T` would gain a type. Both need an explicit cast (see Pointers), and the cast rules do not let mutability be gained either. `&mut T -> &T` follows the same rule. There are no `void` references.
- [ ] **Common type.** A binary operator or `?:` first converts both operands to a common type:
  - Numbers and characters: if one operand's type converts implicitly to the other's, the common type is the other's. Otherwise there is no common type, and it is a compile error. So `u8` with `u16` gives `u16`, `u8` with `usize` gives `usize` and `char` with `rune` gives `rune`, while `u8` with `i8`, `i32` with `f64` and `u32` with `usize` have none.
  - Pointers: a common type exists only if both pointee types are the same or one of them is `void`. The common pointee is `void` if either is `void`, and the common pointer is mutable only if both are. So `*mut A` with `*A` gives `*A`, `*A` with `*void` gives `*void`, `*mut A` with `*mut void` gives `*mut void`, and `*A` with `*B` has none. To compare pointers to unrelated types, compare their addresses: `$cast(usize, a) == $cast(usize, b)`.
  - `nullptr` with a pointer gives that pointer type.
  - A reference operand is read first (see Memory › References), so only its referent's type matters.
  - An unsuffixed literal takes the other operand's type before this rule applies (see Literals).
- [ ] Reading a reference is not a conversion: where a `T` is expected, a `&T` or `&mut T` reads its referent (see Memory › References).
- [ ] Overload resolution ranks implicit conversions (see Functions › Overloading).

### Explicit conversions

- [ ] There are four intrinsics. Each takes the target type first and the operand second:

  | Intrinsic | Purpose | When the value does not fit |
  | --- | --- | --- |
  | `$cast(T, x)` | value conversion | panics |
  | `$saturate(T, x)` | value conversion that clamps | clamps to the range of `T`; NaN becomes 0 |
  | `$truncate(T, x)` | integer conversion modulo 2^bits(T) | discards the high bits; never panics |
  | `$bitcast(T, x)` | bit reinterpretation | not applicable; the sizes must match |

- [ ] Rules shared by all four:
  - `x` is evaluated once, and the result is a value of type `T`.
  - A combination that is not listed below is a compile error. The message names the intrinsics that do accept the pair, if there are any.
  - Run-time panics happen in every build mode, inside `unsafe` or not.
  - If `x` is a constant expression, the conversion happens at compile time, and one that would panic is a compile error. All four intrinsics are constant expressions when `x` is.
  - Converting a value to its own type is allowed and does nothing.
  - The operand has no expected type, so an unsuffixed literal takes its default type. `$cast(f32, 1)` converts an `i32`. `$cast(f64, 3_000_000_000)` is an error, because the literal does not fit in `i32`; write `3_000_000_000i64`. The one exception is `$cast(*T, a)` and `$cast(*mut T, a)`, whose operand is expected to be a `usize`.

#### `$cast`

- [ ] Allowed conversions:

  | From | To | Rule |
  | --- | --- | --- |
  | integer | integer | Panics if the value is not representable in `T`. It never wraps; use `$truncate` for that. |
  | integer | `f32`, `f64` | Rounds to nearest, ties to even. It cannot overflow, and losing precision is not an error. |
  | integer | `char` | Panics outside 0 to 127. |
  | integer | `rune` | Panics unless the value is a Unicode scalar value (so negative values, surrogates and values above U+10FFFF panic). |
  | `f32`, `f64` | integer | Drops the fractional part, rounding toward zero. Panics if `x` is NaN or infinite, or if the result does not fit. |
  | `f64` | `f32` | Rounds to nearest, ties to even. NaN and infinities stay as they are. Panics if a finite value rounds to infinity. |
  | `f32` | `f64` | Exact. |
  | `bool` | integer | 0 or 1. |
  | `char`, `rune` | integer | The code point. Panics if it does not fit in `T`. |
  | `rune` | `char` | Panics above 127. |
  | `char` | `rune` | The same code point. (Also implicit.) |
  | `usize`, pointer | pointer, `usize` | See Pointers. |

- [ ] There is no integer to `bool` conversion; write `x != 0`. There is none from a float to `char`, `rune` or `bool`; go through an integer. For a rounding mode other than toward zero, round the float first.
- [ ] A signalling NaN becomes a quiet NaN (see Primitives › Floats).

#### `$saturate`

- [ ] Allowed: integer to integer, float to integer, and float to float. Not integer to float, which cannot overflow (use `$cast`), and not `bool`, `char`, `rune` or pointers.
- [ ] Integer to integer: clamps to `$min(T)` and `$max(T)`.
- [ ] Float to integer: NaN becomes 0. Otherwise it drops the fractional part, rounding toward zero, and clamps. Infinities clamp to the matching bound.
- [ ] `f64` to `f32`: a finite value that would round to infinity becomes `$max(f32)` or `-$max(f32)`. Infinities and NaN pass through. `f32` to `f64` is exact.
- [ ] It never panics.

#### `$truncate`

- [ ] Allowed: integer to integer, including `usize` and `isize`. Not floats, `bool`, `char`, `rune` or pointers.
- [ ] The result is the unique value of `T` that is congruent to `x` modulo 2^bits(T), where `x` is read as its mathematical value (signed or unsigned according to its type). So narrowing keeps the low bits, a conversion between equal widths changes the sign interpretation (`$truncate(u32, -1)` is `0xFFFF_FFFF`), and widening sign-extends a signed source and zero-extends an unsigned one.
- [ ] It never panics. For `usize` and `isize`, bits(T) is the target's pointer width, so the result depends on the target.

#### `$bitcast`

- [ ] Reinterprets the bits of `x` as a `T` of the same size. A size mismatch is a compile error.
- [ ] Allowed sources: the fixed-width integers, `f32`, `f64`, `bool`, `char` and `rune`. Allowed targets: the fixed-width integers, `f32` and `f64`. A `bool`, `char` or `rune` cannot be the target, because most bit patterns are not valid values of those types.
- [ ] `usize`, `isize` and pointers are not allowed on either side, because their size depends on the target. Aggregates (`type`, arrays, `str`) are not supported in v0.1.
- [ ] Sizes: 1 byte for `i8`, `u8`, `bool` and `char`; 2 for `i16` and `u16`; 4 for `i32`, `u32`, `f32` and `rune`; 8 for `i64`, `u64` and `f64`.
- [ ] The bits are copied exactly, including the sign of `-0.0`, NaN payloads and the quiet bit. It never panics.

#### Pointers

- [ ] Pointers convert only with `$cast`. `$bitcast`, `$saturate` and `$truncate` do not accept them. No pointer conversion needs `unsafe`; only a dereference does.
- [ ] `$cast(*T, a)` and `$cast(*mut T, a)`, where `a` is a `usize`: the pointer to address `a`.
  - An unsuffixed literal `a` is typed `usize`.
  - Panics if `a` is not a multiple of `$alignof(T)`. For a constant `a` this is a compile error. For `*void` and `*mut void` there is no alignment check.
  - The target's null address gives a null pointer (see Memory › Null).
- [ ] `$cast(usize, p)`: the address held by any raw pointer. A null pointer gives the target's null address.
- [ ] `$cast(*U, p)` and `$cast(*mut U, p)`, where `p` is a raw pointer to anything, including `void`: the same address with a new pointee type, with the same alignment check.
- [ ] **Mutability is never gained by a pointer-to-pointer cast.** `$cast(*mut U, p)` where `p` has type `*T` or `*void` is a compile error. Giving it up is allowed, so `$cast(*U, p)` accepts a `*mut T`.
- [ ] The only way to get a `*mut` from a `*` is through the address: `$cast(*mut T, $cast(usize, p))`. This is deliberate. It is explicit, it is easy to find in a review, and it is the programmer's claim that writing through the pointer is valid.
- [ ] A pointer and a reference do not convert into each other, implicitly or explicitly. `$ref(*p)` makes a reference from a pointer, and `$ptr(r)` makes a pointer from a reference (see Memory).
- [ ] `$cast` between `usize` and pointers is a constant expression when its operand is one (see the `$UART_DATA` example in Memory › Pointer conversions).

---

## Expressions

- [ ] Every expression has a compile-time type and is either a place or a value (see Memory › Places).
  - Values: literals, operator results, `$ref` and `$ptr` expressions, ternaries, and calls that do not return a reference.
  - A call that returns a reference is a place: it denotes the referent.
- [ ] Evaluation order is left to right: operands, call arguments, and the elements of array and struct literals. In an assignment the left-hand place is evaluated before the right-hand side. `&&`, `||` and the ternary are the only exceptions (see below).

- [ ] Unary operators `+ - ~ ! *`
  - `+` and `-`: numeric types. `-` on an unsigned type is a compile error.
  - `~`: bitwise NOT, integers only.
  - `!`: `bool` only.
  - `*`: raw-pointer dereference, inside `unsafe` only. `*r` on a reference is a type error.
  - `$ref` and `$ptr` are special forms, not operators (see Memory).

- [ ] Arithmetic `+ - * /`. Remainder operations are runtime functions `mod(a, b)` and `modulo(a, b)`; `mod` and `modulo` are ordinary identifiers and are not language keywords.
  - Both operands are converted to a common type using the implicit conversions (see Conversions › Common type). If there is none, it is a compile error, so mixed signedness and integer/float mixes are errors.
  - `mod` and `modulo` are runtime-provided overloads for integers and floats. They match Fortran's `MOD` and `MODULO`.
    - `mod(a, b)` is the remainder of truncating division: `a - (a / b) * b`. It has the sign of `a`. `mod(7, -3)` is `1`, `mod(-7, 3)` is `-1`.
    - `modulo(a, b)` is the remainder of floored division. It has the sign of `b`. `modulo(7, -3)` is `-2`, `modulo(-7, 3)` is `2`.
    - For unsigned operands the two are identical.
    - Integers: both panic when `b` is zero, in every build mode. `mod($min(iN), -1)` and `modulo($min(iN), -1)` are `0` and do not overflow.
    - Floats, `mod`: `a - trunc(a / b) * b`, computed exactly. The result is always representable, so it is identical on every target (the same as C's `fmod`). A zero result has the sign of `a`.
    - Floats, `modulo`: if `mod(a, b)` is non-zero and its sign differs from `b`'s, the result is `mod(a, b) + b`, rounded; otherwise it is `mod(a, b)`. Because of that rounding, a tiny `a` can produce `b` itself: `modulo(-1.0e-30, 1.0)` is `1.0`.
    - Floats, special cases: if `b` is zero, `a` is infinite, or either operand is NaN, the result is NaN (no panic). If `b` is infinite and `a` finite, `mod` gives `a`; `modulo` gives `a` when `a` is zero or has `b`'s sign, and `b` otherwise.
    - IEEE 754's own `remainder` operation (quotient rounded to nearest) is a third, different operation and is not an operator.
  - Integer overflow, division and division by zero: see Primitives › Integer arithmetic.
  - Arithmetic on pointers: see Memory › Pointer arithmetic.

- [ ] Exponentiation `**`
  - Right-associative and binds tighter than a unary operator on its left: `-x ** 2` is `-(x ** 2)`, and `2 ** 3 ** 2` is `2 ** 9`. The right operand may itself be unary: `x ** -1`.
  - The operands are not converted to a common type. An unconstrained literal exponent takes its default type, so in `x ** 2` the exponent is `i32`.
  - Float base, integer exponent (any integer type): the result has the base's type. It is computed by repeated multiplication (exponentiation by squaring, in an order the spec fixes), so results are identical on every target. `x ** 2` is exactly `x * x`. `x ** 0` is `1.0`, even for NaN. A negative exponent gives `1.0 / (x ** -n)`.
  - Float base, float exponent (common float type): the power function. There is no universal correct-rounding guarantee: each implementation must document its accuracy (for example, the maximum error in ULPs per target), and results may differ between targets. Use an integer exponent where exact, portable results matter. Not allowed in constant expressions.
  - Integer base, integer exponent: the result has the base's type. Overflow follows the integer overflow rules. A negative exponent panics.

- [ ] Bitwise `& | ^`: integers only, common type. Not defined on `bool`.

- [ ] Shifts `<< >>`
  - The left operand is any integer type, and the result has that type. The count is any integer type; the two operands do not need a common type.
  - `<<` discards the bits shifted out, with no overflow check.
  - `>>` is logical (zero-filling) for unsigned operands and arithmetic (sign-extending) for signed ones.
  - A count that is negative or at least the bit width panics in every build mode. If the count is a constant, it is a compile error.

- [ ] Equality `== !=`
  - Defined on numeric types (common type), `char`, `rune`, `bool`, `str` (byte contents) and raw pointers (addresses; the operands are converted to a common pointer type, see Conversions › Common type; `nullptr` is accepted).
  - `char` compared with `rune` converts the `char` to `rune`.
  - References are read like any other operand, so `r1 == r2` compares the referents. To compare identity, use `$ptr(r1) == $ptr(r2)`.
  - Comparing a reference with `nullptr` is a compile error.
  - User-defined types have no `==`.
  - NaN follows IEEE 754: `x == x` is `false` when `x` is NaN.

- [ ] Ordering `< <= > >=`: integers, floats, `char`, `rune`, and raw pointers with the same pointee type. Not `bool` or `str`.

- [ ] Logical `&& ||`: `bool` operands. The right operand is evaluated only when needed.

- [ ] Assignment `= += -= *= /= &= |= ^= <<= >>=`
  - The left side must be a mutable place. The right side must convert implicitly to the left side's type.
  - The result type is `void`, so `a = b = c` and `if a = b` are errors.
  - `a op= b` means `a = a op b`, with the place `a` evaluated once.
  - There is no `++` or `--`. Write `+= 1`.

- [ ] Postfix
  - Indexing `a[i]`:
    - arrays: `i` is `usize` (an unsuffixed literal is typed `usize`), bounds-checked, panics when out of range
    - `str`: returns a `u8` (see `str`)
    - raw pointers: inside `unsafe` only, `i` is `usize` or `isize`, not bounds-checked
  - Call `f(x)`: arguments evaluated left to right.
  - `%` for field access and method calls on a value: `p%x`, `s%length()`.
  - `.` for functions associated with a type, called without a receiver: `%Age.init(42)`.

- [ ] Ternary `c ? a : b`
  - `c` is `bool`. `a` and `b` have a common type, and neither is `void`.
  - Only the selected branch is evaluated.
  - Right-associative. The result is a value, not a place.

- [ ] Precedence, loosest to tightest:

  | Level | Operators | Associativity |
  | --- | --- | --- |
  | 1 | `=` and compound assignment | right (but no chaining, since the result is `void`) |
  | 2 | `? :` | right |
  | 3 | `\|\|` | left |
  | 4 | `&&` | left |
  | 5 | `== !=` | none |
  | 6 | `< <= > >=` | none |
  | 7 | `\|` | left |
  | 8 | `^` | left |
  | 9 | `&` | left |
  | 10 | `<< >>` | left |
  | 11 | `+ -` | left |
  | 12 | `* /` | left |
  | 13 | unary `+ - ~ ! *` | prefix |
  | 14 | `**` | right |
  | 15 | postfix `[]`, `()`, `%` (member), `.` (associated function) | left |

  - Equality and ordering are non-associative: `a < b < c` and `a == b == c` are parse errors.
  - Bitwise operators bind tighter than equality, unlike C: `f & M == E` means `(f & M) == E`.
  - Lexer note: `**` in prefix position is two dereferences (`**p`), and in a type it is a pointer to a pointer (`**T`).

---

## Statements

- [ ] Statement kinds: `let`, `const`, expression statement, assignment, block, `unsafe` block, `if`, `while`, `return`, `break`, `continue`.
- [ ] There is no `for` in v0.1 (it needs iterators; planned for v0.2).
- [ ] Blocks and `if` are statements, never values. `let auto :: x = if ...` is an error; use `?:` for a conditional value.

- [ ] Blocks
  - `{ ... }` introduces a scope. A block has no value.
  - A binding is visible from its declaration to the end of its block.
  - A binding may shadow one from an enclosing scope. The outer binding is unchanged and visible again after the block. Declaring the same name twice in one scope is an error.
  - Parameters belong to the outermost scope of the function body, so a `let` with a parameter's name in that scope is a redeclaration error.

- [ ] Expression statements
  - `expr;` evaluates the expression and discards its value.
  - It must be a call (function, method or intrinsic). Any other expression statement, such as `a + b;` or `x;`, is a compile error because it has no effect.
  - A `void` call is valid here and nowhere that needs a value.

- [ ] `if` / `else if` / `else`
  - The condition must be `bool`. Braces are always required.

- [ ] `while`
  - The condition must be `bool` and is evaluated before every iteration. Braces are required. No `else`.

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

---

## Bindings

- [ ] `let`
  - `let [mut] T :: name [= expr];` or `let [mut] auto :: name = expr;`. Only inside functions.
  - With `auto`, the initializer is required and gives the binding its type. Literal defaults apply (`i32`, `f64`, `rune`).
  - With an explicit type, the initializer must convert implicitly to it.
  - A binding without an initializer must be `mut`: `let mut i32 :: x;` is valid, `let i32 :: y;` is an error.
  - Reference and pointer bindings must be initialised at declaration.

- [ ] Mutability
  - Bindings are immutable by default. `mut` is a property of the binding, not of the value or the type.
  - A mutable binding may be assigned, passed to `$ref(mut ...)` or `$ptr(mut ...)`, and used as the receiver of a `&mut self` method.
  - Fields and elements follow the mutability of the place that contains them (see Memory › Places).
  - `&mut T` parameters are subject to the aliasing rule (see Memory › Aliasing).

- [ ] Definite assignment
  - Reading a binding that is not definitely assigned is a compile error.
  - A read is any use as a value, a compound assignment, or `$ref` / `$ptr` of the binding. A plain assignment `x = e;` is not a read.
  - A binding is definitely assigned:
    - after a `let` with an initializer, or after `x = e;`
    - after an `if` chain that has an `else`, if it is definitely assigned at the end of every branch that does not terminate. Without an `else`, only if it was assigned before the `if`.
    - after a `while`, if it was assigned before the loop. For `while true`, if it is assigned at every `break`.
  - In unreachable code every binding counts as assigned.
  - A binding must be assigned as a whole before any field or element is written. Use a struct or array literal.

- [ ] `static`
  - Static declarations inside `impl` blocks are not settled in the 0.1.3 grammar and are not implemented here. Do not add syntax until a separate language-design decision defines it.

- [ ] `const`
  - `[pub] const T :: $NAME = expr;`. The name is `$` followed by an upper-case letter.
  - Allowed wherever a declaration is allowed:
    - at module level (and in global-scope files): named `$NAME` inside the module, `path.$NAME` from another module
    - `const` semantics inside an `impl` block are unresolved and are not established by 0.1.3; do not assume `%Type.$NAME` syntax.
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
    - an array or struct literal whose elements are constant expressions
  - Not constant expressions: function and method calls, variables, statics (even immutable ones), `$ref`, `$ptr`, pointer dereference, and volatile access.
  - Evaluation follows run-time semantics exactly, with two differences:
    - Anything that would panic at run time is a compile error, in every build mode. In particular, integer overflow is always an error, never wrapping, so a constant's value never depends on the build mode.
    - `&&`, `||` and `?:` evaluate only the operand they select, so a panic in an unselected branch is not an error.
  - Float operations use IEEE 754 exactly as at run time (same rounding, no FMA, no flushing), so a constant has the same value as the equivalent run-time computation.
  - A NaN produced during constant evaluation is the positive canonical quiet NaN (`0x7FC00000` for `f32`, `0x7FF8000000000000` for `f64`). The sign and payload of a run-time NaN are target-defined.

---

## Types

- [ ] `type` declarations: `type %Name { [pub] T :: field; ... }`
  - User-defined type names carry the `%` sigil.
  - Nominal: two types with identical fields are still distinct.
  - Declaration order fixes the order of positional struct literals. The memory layout (field order, padding) is unspecified, and the compiler may reorder fields. `$[layout("C")]` fixes the layout (see Attributes).
  - Fields and `impl` members share one namespace per type: a method, static function, static binding or constant may not have the same name as a field. It is a redeclaration error.
  - No direct self-containment: `%Node` cannot contain a `%Node` or a `[N]%Node`. Recursion through a raw pointer (`*%Node`) is allowed.
  - Empty types are allowed (`type %Empty {}`) and have size 0. Pointer arithmetic on a pointer to a zero-sized type is a compile error.
  - Fields are private to the module by default; `pub` exposes them.
  - Construction: see Literals › Struct literals.

- [ ] Arrays `[N]T`
  - The length comes first, so the type reads left to right and matches indexing: `[2][3]f64` is 2 rows of 3, and `a[i][j]` has `i < 2` and `j < 3`.
  - `N` is a constant expression of integer type with value at least 1. The length is part of the type.
  - Elements are contiguous with no padding between them: `$sizeof([N]T)` is `N * $sizeof(T)`. Multi-dimensional arrays are therefore row-major (the last index varies fastest), unlike Fortran.
  - Indexing is bounds-checked (see Expressions › Postfix).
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
    - The first tier with a viable candidate wins. Within it, the overloading rules (see Functions) apply to the remaining arguments. Receiver form is never traded off against argument conversions.
    - A receiver that is already a reference passes through unchanged, so `$ref(v)%get()` forces `&self` on a mutable `v`.
    - "Mutable place" has the meaning given in Memory › Places. Adding or removing `mut` on a binding can change which overload runs.
    - By-value overload sets need no tier: they copy the receiver.
  - A temporary receiver is an immutable place and lives until the end of the enclosing statement.

- [ ] Static functions
  - `[pub] static func name(...)` inside an `impl`. Called as `%Type.name(...)`. Calling one through a value (`p%origin()`) is an error.
  - A function in an `impl` with neither a receiver nor `static` is an error, and so is `static` combined with a receiver.

---

## Functions

- [ ] `[pub] func name(params) [-> T] { body }`, at module level. Members of `impl` blocks: see Types. There are no nested functions.
  - Parameters: `[mut] T :: (name | wildcard)`. Immutable by default. A `mut` parameter is a local copy and never affects the caller.
  - No return type means `void`. `-> void` is equivalent.
  - `pub` makes the function visible to other modules.

- [ ] Parameter passing
  - By value (a copy). References and pointers are copied as values and share their referent.
  - Callers always write `$ref(...)`, `$ref(mut ...)` or `$ptr(...)` explicitly. A method receiver is the only exception.
  - The number of arguments must match. No default arguments and no variadics.
  - The calling convention between Xenon functions is unspecified. The compiler may pass a small struct field by field in registers and a large one through a hidden pointer. The observable behaviour is always a copy. `extern` functions use the C ABI (see Foreign functions).

- [ ] Recursion and mutual recursion are allowed. Tail calls are not guaranteed to be optimised. There is no stack-overflow detection in v0.1.

- [ ] Functions may carry the attributes `$[noreturn]` and, on `extern` functions, `$[link_name("...")]` (see Attributes).

- [ ] Overloading
  - A signature is the name plus the parameter types, plus the owning type and receiver form for `impl` members. The return type and parameter `mut` are not part of it.
  - `&T`, `&mut T`, `*T` and `*mut T` are distinct types for overloading.
  - `extern` functions cannot be overloaded (each is one linker symbol).
  - Resolution:
    1. **Viable candidates:** same name (and owning type), same number of parameters, and every argument converts to its parameter using only implicit conversions (see Conversions).
    2. **Literals:** an unsuffixed literal (including `-literal`) may take a candidate parameter's type when the Literals rules allow it. That counts as an exact match. A candidate whose parameter the literal cannot take is not viable.
    3. **Conversion rank, per argument:** exact is best. A widening is ranked by its number of width doublings (`u8 -> u16` is 1, `u8 -> u32` is 2, `f32 -> f64` is 1); fewer is better. A widening to `usize` or `isize` is incomparable with a widening to any other type, because its width depends on the target; exact still beats it. Reading a reference (using a &T or &mut T where a T is expected) is viable but ranks below every conversion that keeps the reference. Among reading conversions, the rest of the conversion is ranked as if the argument were the referent. All other implicit conversions (`char -> rune`, `&mut T -> &T`, `nullptr` to a pointer, and the pointer conversions) rank below exact. Pointer conversions are ranked by what they give up (see Conversions › Implicit conversions): one that gives up a strict subset of another's capabilities is better. For an argument of type `*mut T`, `*T` beats `*void`, while `*T` and `*mut void` are incomparable. 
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
  - Method calls apply the receiver rule (see Types › Methods) first, then these rules to the remaining arguments.

- [ ] Required functions
  - The language does not require `main`. The selected environment's `required_functions` list names the functions a program must define, with their signatures (see Compiler Toolchain › Environments). An omitted return type means `void`.
  - The `hosted` environment requires `main.main(usize, **u8) -> i32 | void`:
    - the argument count, and a pointer to the first of that many arguments
    - each argument is the operating system's own NUL-terminated byte string, unchanged. No encoding is guaranteed, so arguments are not `str`. Reading them requires `unsafe`.
    - the return value is the process exit code. A `void` `main` exits with code 0.
  - On a hosted target that passes no program arguments (Windows in v0.1), the entry is `main.main() -> i32 | void` (see Compiler Toolchain › Targets).
  - An entry is the widest signature the environment calls. A program may omit trailing parameters, so `main()`, `main(usize)` and `main(usize, **u8)` all satisfy the hosted entry. Parameters may not be retyped, reordered or added. The return type must be one the entry lists.
  - Attributes are not part of a signature: a `$[noreturn]` function with return type `void` satisfies `-> void`.

---

## Modules

### Files and module declarations

- [ ] One source file is one module. There are no inline modules.
- [ ] A file that begins with `module path;` declares a named module. `path` is one or more identifiers joined by `.` (`module physics.units;`).
- [ ] A file without a `module` declaration is a **global-scope file** (see Global scope).
- [ ] `import` declarations follow the `module` declaration (or open a global-scope file) and come before every other declaration.
- [ ] A module's name comes only from its declaration. File names and directories are irrelevant, and the analyser never assumes a layout.
- [ ] Nesting is only naming: `a` and `a.b` may both exist and have no relationship. A prefix alone is not a module, so `import verification;` is an error if only `verification.age` exists.

### Discovery

- [ ] The project's modules are exactly the files listed in `project.source_files` in `xenon.toml`, with paths relative to the project root (the directory containing `xenon.toml`). Nothing in the project is discovered automatically.
- [ ] Standard-library modules are the one exception. They are found under `<installation>/stdlib/<name>/module.toml` and parsed only when a module imports them. v0.1 ships none. (The runtime is a global-scope file, not a module; see Runtime.)
- [ ] The root `std` is reserved for the future standard library. A user module whose name is `std` or starts with `std.` is an error, so a standard-library module added later can never clash with an existing program.
- [ ] The environment supplies `runtime.xe`, a global-scope file that is not listed in `source_files` (see Runtime).
- [ ] Errors:
  - two files declaring the same module name
  - the same file listed twice
  - importing a module that no file declares
  - an import cycle, including a module importing itself
- [ ] Every function in the environment's `required_functions` list must exist with a matching signature (see Functions › Required functions and Compiler Toolchain › Environments).

### Imports

- [ ] `import path;` imports a whole module. There are no aliases, globs, item imports or `use`.
- [ ] An imported module's items are named by its full path: after `import utils.helpers;`, write `utils.helpers.f()`. There is no last-segment shorthand.
- [ ] There is no `crate`, `self` or `super` path root.
- [ ] Imports are not transitive and are never re-exported. If `a` imports `b`, a module that imports `a` must also import `b` to name `b`'s items.
- [ ] An import whose module is never named produces a warning.

### Paths

- [ ] `.` separates module path segments and the item: `math.add`, `physics.$K_E`, `geometry.%Point`.
- [ ] `.` reaches modules and type static members: `%Counter.total`, `geometry.%Point.origin()`, `%Vector2.$ZERO`.
- [ ] Global-scope items are reached by ordinary lookup; the EBNF has no leading `::` global-root syntax. `::` is reserved for declaration type/name separation.
- [ ] Sigils keep paths unambiguous: `$` marks constants and intrinsics, `%` marks types, and plain identifiers are modules, functions and variables.

### Name lookup

- [ ] An unqualified name is looked up in the local scopes from innermost outward, then in the current module, then in the global scope.
- [ ] Imported modules are never searched. Their items always need a full path.
- [ ] The first scope that declares the name wins, together with all its overloads. Declarations of the same name in outer scopes are hidden, not merged: a module function `say(i32)` hides the global `say(str)`, so write the explicitly scoped name only if a future global-scope rule provides that syntax.
- [ ] An unresolved name is a compile error.

### Global scope

- [ ] All global-scope files, the listed ones and `runtime.xe`, share one namespace: the **global scope**.
- [ ] A `pub` declaration in a global-scope file is visible, without an import, in every module and every global-scope file.
- [ ] A declaration without `pub` is private to its file.
- [ ] A global-scope file may have imports. They apply only to that file.
- [ ] Two global-scope files may declare `pub` functions with the same name; together they form one overload set, and identical signatures are an error. Any other duplicate name (types, constants, or a function and a type) is an error.
- [ ] A global-scope file may contain anything a module can: functions, types, `impl` blocks, statics and constants.
- [ ] Example. `libs/utils.xe` has no `module` line:

  ```
  pub func say(str :: s) {
      println(s);
  }
  ```

  A listed module uses it:

  ```
  module main;

  func main() -> i32 {
      say("Ping");     // ordinary lookup reaches the global scope
      return 0;
  }
  ```

### Visibility

- [ ] Everything is private to its module by default. `pub` applies to functions, types, fields, `impl` members, statics and constants.
- [ ] Modules have no visibility of their own.
- [ ] An item of another module is accessible if it is `pub` and its module is imported. Members of a type's own `impl` are the exception: they are reachable through a value of the type (see Types › `impl`).
- [ ] A `pub` declaration may not expose a private type: `pub func f() -> %Secret`, a `pub` field of type `%Secret`, and `pub const %Secret :: $X` are errors when `%Secret` is not `pub`.

### Constructors that protect invariants

- [ ] A type with a private field can only be built by a struct literal inside its own module.
  Static function syntax and static/const semantics inside `impl` blocks are not decided for 0.1.3, so no constructor declaration is specified here.

  ```
  module verification.age;

  pub type %Age {
      u8 :: years;   // private
  }

  ```

---

## Attributes

- [ ] An attribute is written `$[name]` or `$[name(args)]` on the line(s) directly before a declaration. Several attributes may be stacked, in any order.
- [ ] Arguments are literals. In v0.1 every attribute argument is a string literal.
- [ ] An unknown attribute, an attribute on a declaration it does not apply to, a wrong argument, and the same attribute twice on one declaration are all compile errors.
- [ ] v0.1 defines exactly three attributes:

### `$[noreturn]`

- [ ] Applies to functions, including `extern` functions. Takes no arguments.
- [ ] Declares that the function never returns to its caller: it panics, exits or loops forever.
- [ ] The return type must be omitted or `void`.
- [ ] A call to it counts as terminating in return-path checking and definite assignment (see Statements › Termination).
- [ ] For an ordinary function, the compiler checks it: the body must terminate and must not contain `return`. For an `extern` function the compiler trusts it; if the function returns, the behaviour is undefined.

### `$[link_name("symbol")]`

- [ ] Applies to `extern` functions only.
- [ ] Sets the linker symbol the declaration binds to. Without it, the symbol is the declared name.
- [ ] Lets a Xenon name differ from the C name: `$[link_name("sqrt")] extern func c_sqrt(f64 :: n) -> f64;`.
- [ ] The argument must be a non-empty string. Two `extern` declarations with the same symbol are an error.

### `$[layout("C")]`

- [ ] Applies to `type` declarations only. `"C"` is the only argument accepted in v0.1.
- [ ] Without it, the compiler chooses the memory layout and may reorder fields, typically to reduce padding.
- [ ] With it, the layout is exactly what the target's C compiler would give the equivalent `struct`:
  - fields are stored in declaration order
  - each field is placed at the next offset that is a multiple of its alignment, with padding bytes inserted before it as needed
  - the size is rounded up to a multiple of the largest field alignment, so arrays of the type keep every element aligned
  - the type's alignment is its largest field alignment
- [ ] Example on x86-64 Linux:

  ```
  $[layout("C")]
  type %Sample {
      u8  :: flags;   // offset 0, then 7 padding bytes
      f64 :: value;   // offset 8
      u16 :: id;      // offset 16, then 6 padding bytes
  }                   // $sizeof = 24, $alignof = 8
  ```

  Without the attribute the compiler may store `value`, `id`, `flags` in that order, giving a size of 16.
- [ ] Uses:
  - passing structs to and from C (required for any struct in an `extern` signature)
  - describing memory-mapped hardware register blocks, binary file formats and network packets, where every offset matters. For hardware, check that the C rules insert no padding where the device has none; packed layouts are not supported in v0.1.
- [ ] Every field must have a type allowed across the FFI boundary (see Foreign functions). A nested struct field must itself be `$[layout("C")]`.
- [ ] An empty `$[layout("C")]` type is an error (C has no empty structs).
- [ ] Padding bytes have unspecified values.

---

## Foreign functions

- [ ] Extern declarations are established at the grammar level with this syntax:

  ```xenon
  extern func c_malloc(usize :: size) -> *mut void;
  pub extern func c_free(*mut void :: ptr);
  ```

  An extern declaration has a signature and no Xenon body. This repository stage implements only its lexer/parser representation; ABI validation, C linking, and FFI semantics are not implemented.
- [ ] `extern func name(params) [-> T];` declares a function implemented outside Xenon. It has no body and uses the target's C calling convention.
  - `$[link_name("symbol")]` sets the linker symbol. Without it, the symbol is the declared name.
  - Calling an `extern` function requires `unsafe`: the compiler cannot check what it does.
  - `extern` functions may be `pub`. They cannot be overloaded (each is one symbol) and cannot be members of an `impl`.
  - `$[noreturn]` may be applied to an `extern` function. The compiler trusts it; if the function returns, the behaviour is undefined.
  - C variadic functions (`printf`) cannot be declared in v0.1.
  - Calls go one way only in v0.1: Xenon can call C, but C cannot call Xenon (no exported functions, no callbacks; there are no function pointer types).
  - To expose a foreign function safely, wrap it in an ordinary function with an `unsafe` block, keeping the `extern` declaration private (see Runtime for examples).

  ```
  $[link_name("malloc")]
  extern func c_malloc(usize :: size) -> *mut void;

  $[link_name("free")]
  extern func c_free(*mut void :: p);
  ```

- [ ] Types allowed in an `extern` signature, with their C equivalents:

  | Xenon | C |
  | --- | --- |
  | `i8` … `i64`, `u8` … `u64` | `int8_t` … `int64_t`, `uint8_t` … `uint64_t` |
  | `isize`, `usize` | `intptr_t`, `size_t` |
  | `f32`, `f64` | `float`, `double` |
  | `bool` | `_Bool` |
  | `char` | `uint8_t` (`XenonChar`) |
  | `rune` | `uint32_t` (`XenonRune`) |
  | `*T`, `*mut T` | `const T *`, `T *` |
  | `*void`, `*mut void` | `const void *`, `void *` |
  | `*[N]T`, `*mut [N]T` | `const T (*)[N]`, `T (*)[N]` |
  | `$[layout("C")]` type | the equivalent `struct`, by value or behind a pointer |
  | `str` (parameter only) | `const uint8_t *bytes, size_t length` (see below) |
  | `void` (return only) | `void` |

  - The environment's `libruntime.h` defines `XenonChar` and `XenonRune`, so C code that Xenon calls can use them (see Compiler Toolchain › The C runtime).
  - Arrays have the same layout as in C: `[N]T` is `T arr[N]`. They may be fields of `$[layout("C")]` types (C passes such structs by value, array included) and may sit behind a pointer. An array cannot be an `extern` parameter or return type, because C cannot pass or return arrays by value (an array parameter in C is really a pointer).
- [ ] Values coming back from C are checked against Xenon's guarantees:
  - A returned `bool` must be 0 or 1, a returned `char` at most 127, and a returned `rune` a Unicode scalar value. Anything else panics, in every build mode.
  - A returned `$[layout("C")]` struct is checked the same way, field by field, including nested structs and array elements.
  - Values read through a pointer are not checked: if C wrote an invalid `bool`, `char` or `rune` to memory, reading it is undefined behaviour (such reads already require `unsafe`).
- [ ] Not allowed: references, arrays as parameters or return values, `str` as a return type, and user-defined types without `$[layout("C")]` by value.

### User-defined types

- [ ] **By value.** A `$[layout("C")]` type may be passed to and returned from `extern` functions by value. It is passed exactly as the target's C ABI passes the equivalent `struct`, which may be in registers or through a hidden pointer depending on its size and the target.

  ```
  $[layout("C")]
  type %Vec3 {
      pub f64 :: x;
      pub f64 :: y;
      pub f64 :: z;
  }

  $[link_name("vec3_cross")]
  extern func c_cross(%Vec3 :: a, %Vec3 :: b) -> %Vec3;
  ```

  ```c
  typedef struct { double x, y, z; } Vec3;
  Vec3 vec3_cross(Vec3 a, Vec3 b);
  ```

- [ ] **Behind a pointer.** `*%T` and `*mut %T` to a `$[layout("C")]` type are C pointers to the equivalent `struct`, and C may read and write the fields.
- [ ] **Opaque handles.** A pointer to a type *without* `$[layout("C")]` may also cross the boundary, but C must treat it as opaque: store it and hand it back, never dereference it. Dereferencing it from C is undefined behaviour.
  - To hold a C library's opaque handle (C's `FILE *`, for example), declare an empty type and use a pointer to it. This is type-safe where `*void` is not, since a `*mut %CFile` cannot be confused with any other pointer:

    ```
    type %CFile {}

    $[link_name("fopen")]
    extern func c_fopen(*u8 :: path, *u8 :: mode) -> *mut %CFile;

    $[link_name("fclose")]
    extern func c_fclose(*mut %CFile :: file) -> i32;
    ```

- [ ] **Privacy.** Field privacy is a Xenon rule. C sees and may change every field of a `$[layout("C")]` type, `pub` or not.
- [ ] **Methods.** `$[layout("C")]` types may have `impl` blocks like any other type. Methods do not affect the layout.
- [ ] **Not supported in v0.1:** C unions, bit-fields, packed structs and flexible array members. C enums have an implementation-defined size; bind them as the fixed-width integer type the C compiler uses (usually `i32`).
- [ ] `str` parameters
  - A `str` parameter is lowered to two consecutive C parameters: the byte pointer, then the length. In C terms, `str :: message` becomes `const uint8_t *bytes, size_t length`.
  - Only scalars cross the boundary, so the ABI is the same on every target. (Passing a two-word struct by value differs between ABIs: System V passes it in two registers, Windows x64 through a hidden pointer.)
  - The bytes are valid UTF-8 and not NUL-terminated, so a `str` can never be passed where a C string is expected.
  - The foreign function must not write through the pointer.

  ```
  // Xenon
  $[link_name("xenon__panic")]
  extern func rt_panic(str :: message);
  ```

  ```c
  /* C */
  void xenon__panic(const uint8_t *bytes, size_t length);
  ```

---

## Runtime

- [ ] The runtime is the global-scope file `runtime.xe` of the selected environment (see Modules › Global scope). Its `pub` items are visible in every module without an import.
- [ ] Platform-specific behaviour is not written in Xenon. The runtime calls a short list of C hooks that the environment's `libruntime.c` implements (see Compiler Toolchain › The C runtime). The contents below are provisional.
- [ ] The `hosted` runtime provides:
  - **Constants:** `$NaN`, `$Inf`, `$NegInf` (`f64`) and `$NaN32`, `$Inf32`, `$NegInf32` (`f32`). `$NaN` and `$NaN32` are the canonical quiet NaN (see Bindings › Constant expressions).
  - **`panic(str)`:** `$[noreturn]`. Writes the message to standard error and terminates the program with a non-zero exit status. It never returns. There is no unwinding. Every panic the spec describes (bounds checks, overflow in debug builds, failed `$cast`, and so on) behaves this way.
  - **`assert(bool, str)`:** panics with the message when the condition is `false`, in every build mode.
  - **`abs`:** overloads for `i8`, `i16`, `i32`, `i64`, `isize`, `f32` and `f64`. Integer `abs` of `$min(iN)` overflows (see Primitives › Integer arithmetic). Float `abs` clears the sign bit, as IEEE 754 specifies, so `abs(-0.0)` is `0.0` and NaN stays NaN.
  - **`sqrt`:** `f32` and `f64` overloads, correctly rounded, as IEEE 754 requires.
  - **`exp`:** `f32` and `f64` overloads. Accuracy is implementation-defined and must be documented, as for `float ** float`.
  - **`is_nan`, `is_inf`, `is_finite`:** `f32` and `f64` overloads. Classify by bit pattern, so they are exact and never raise a floating-point exception. `is_inf` is true for both infinities. `is_finite` is false for NaN and both infinities.
  - **`exit(i32)`:** `$[noreturn]`. Terminates the program with the given exit status.
  - **`print(str)`:** writes the string's bytes to standard output, unchanged. No newline is added.
  - **`println(str)`:** `print`, followed by `"\n"`. The newline is always `\n`, on every target.
- [ ] The runtime has no `pow`: use `**`.

### Exit status

- [ ] The exit status is the Xenon Exit Code Standard. It is the same on every target.

  | Status | Meaning |
  | --- | --- |
  | `0` | Success. `main` returned `void` or `0`. |
  | `1` to `100` | Defined by the program. |
  | `101` | Panic. |
  | `102` to `125` | Unassigned. Reserved for the runtime, and not given a meaning in v0.1. |
  | `126` to `255` | Not assigned by Xenon. Operating systems and shells use them (126 and 127 for "cannot run" and "not found", 128 + n for death by signal). A program may exit with them. |

- [ ] A program may exit with any status in `0` to `255`, including `101`. The runtime does not stop a program from exiting with a status that is also a panic status, so an exit status of 101 does not prove that a panic occurred.
- [ ] Panic: every panic the language or the runtime raises ends the process with status 101. That covers `panic`, a failed `assert`, integer overflow in a debug build, failed bounds, null, alignment and cast checks, and an out-of-range exit status.
- [ ] Range: POSIX keeps only the low 8 bits of an exit status, so `256` would arrive as `0`, which is success. A status outside `0` to `255` is therefore a panic, and so is a negative one. This applies to `exit` and to the value `main` returns, on every target, including those whose operating system accepts wider values.
- [ ] Signals and crashes: a status above 128 that comes from a signal is the operating system's, not Xenon's. A conforming program should not crash this way, because the language checks null dereferences and bounds itself.

---

## Compiler Toolchain

### Targets, environments and the runtime

- [ ] A build is defined by three things. The project file selects only the target; the target decides the environment.

  | Concept | Answers | Examples |
  | --- | --- | --- |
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
- [ ] The Xenon 0.1.3 standard library is empty. Runtime-provided functions are separate from standard-library modules and must not be presented as stdlib modules.

### Configuration (`config/config.toml`)

- [ ] `config.toml` holds the toolchain's version and the list of targets it can build for:

  ```toml
  [toolchain]
  version = "0.1.0"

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
      "main.main(usize, **u8) -> i32 | void",
  ]
  required_hooks = [
    "xenon__panic",
    "xenon__exit",
    "xenon__print",
    "xenon__sqrt",
    "xenon__sqrtf",
    "xenon__exp",
    "xenon__expf",
  ]
  ```

  - `required_functions`: signatures in Xenon syntax. `|` in the return position lists the accepted return types. The matching rules are in Functions › Required functions.
  - `required_hooks`: the C symbols the environment's `libruntime.c` must define (see The C runtime).
- [ ] `runtime.xe` is the environment's global-scope runtime file (see Runtime). `libruntime.c` and `libruntime.h` are its C half (see The C runtime).

### Targets

- [ ] A target is a `[targets.<name>]` table in `config/config.toml`, or a target file in the project (see The project file). Both use the same keys.

  | Key | Required | Meaning |
  | --- | --- | --- |
  | `llvm_triple` | yes | The LLVM target triple. |
  | `pointer_width` | yes | 16, 32 or 64 bits: the width of `usize`, `isize` and pointers. It must agree with the triple. |
  | `null_address` | yes | The address of a null pointer (see Memory › Null). |
  | `environment` | yes | The environment this target belongs to. v0.1: `"hosted"`. |
  | `cpu` | no | The CPU model, selecting the instruction set. |
  | `entry_arguments` | no | Default `true`. When `false`, the target passes no program arguments and the entry is `main.main() -> i32 | void`. |

- [ ] Floating point is not configurable. Every target provides IEEE 754 binary32 and binary64 with the semantics in Primitives, and a project cannot change that.

### The C runtime (`libruntime.c`)

- [ ] The toolchain turns the program's `.xe` files into LLVM IR and compiles them together with the environment's `libruntime.c`, using a C compiler for the target's triple. The C file is the platform-specific part of the runtime, and it has two jobs: implementing the hooks, and calling the program's entry function.
- [ ] One `libruntime.c` serves every target of its environment. Differences between targets are handled in C, with the compiler's own predefined macros (`_WIN32`, `__linux__`) and with one macro the toolchain defines from the target: `XENON_ENTRY_ARGUMENTS`, which is `1` or `0` according to `entry_arguments`.
- [ ] `libruntime.h` declares everything the two halves share: the hooks, the entry function, and the typedefs `XenonChar` and `XenonRune`. The toolchain adds the environment's directory to the include path, so `libruntime.c` writes `#include "libruntime.h"`.

#### Hooks

- [ ] The Xenon runtime reaches the platform only through hooks: C functions that the environment's `libruntime.c` defines.

  | Hook | C signature |
  | --- | --- |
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
  | --- | --- | --- |
  | `project.name` | yes | The project's display name. Free text; it does not affect the build. |
  | `project.executable_name` | yes | The executable's file name, without an extension. It starts with a letter or `_`, followed by letters, digits, `_` or `-`. The executable is written to the `binary` directory, and on Windows targets the compiler adds `.exe`. |
  | `project.source_files` | yes | The project's source files, relative to the project root (see Modules › Discovery). |
  | `build.target` | yes | The name of a target in `config.toml`, or the path of a target file in the project (any value ending in `.toml`). The target decides the environment. |
  | `build.optimisation` | no | `"debug"` (default) or `"release"`: the optimisation level. It also determines integer overflow behaviour: debug builds panic, release builds wrap (see Primitives › Integer arithmetic). It never changes floating-point results. |

- [ ] A project may define its own target in a file: `target = "targets/arm-linux.toml"`. The file holds one target, with the keys of a `[targets.<name>]` table at its top level. It uses its environment's `libruntime.c`.
- [ ] Unknown sections and keys are errors. In particular there is no `environment` key (the target decides it) and no `[capabilities]` table (floating point is not configurable).

### Planned: freestanding targets

- [ ] Not in v0.1. Bare-metal targets such as microcontrollers are the intended second environment, `freestanding`: no operating system, no standard output, no exit status. The language already has what such programs need (raw pointers, `unsafe`, volatile access, `$[layout("C")]`, `extern`). What the toolchain would still need to define:
  - the entry contract, probably `main.main() -> void` marked `$[noreturn]`. An Arduino-style `setup()` and `loop()` would be a further environment
  - startup code and a linker script: the vector table, the initial stack pointer, initialising data and zeroing `.bss`, then calling the entry function. One `libruntime.c` per environment cannot hold startup code for every chip, so freestanding targets would need per-target `c_source` and `linker_script` keys
  - the compiler's builtins library, for CPUs without hardware floating point or 64-bit division
  - the math functions `sqrt` and `exp`, either from a math library or as compiler intrinsics
  - target features such as whether a heap allocator exists
  - a `xenon__panic` that has no standard error to write to

---

## Open questions

- None at present.
