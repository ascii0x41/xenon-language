# Primitives

- [ ] Integers: `i8 i16 i32 i64`, `u8 u16 u32 u64`, `isize`, `usize`
  - Signed integers use two's complement.
  - `usize` (unsigned) and `isize` (signed) are pointer-width on the target and at least 16 bits wide. Each is a distinct type from every fixed-width integer, even when the widths match.
  - `i128` and `u128` are planned, not in v0.1.

- [ ] Floats: `f32 f64` (IEEE 754 binary32 / binary64)
  - Every operation is rounded to its own type, round-to-nearest-ties-to-even. No extended intermediate precision, no implicit fused multiply-add, no reassociation, no flushing of subnormals to zero.
  - Division by zero and invalid operations follow IEEE 754 (±inf, NaN) and do not panic.
  - `-0.0` and `0.0` are distinct values that compare equal under `==`. NaN compares unequal to everything, including itself.
  - There are no NaN or infinity literals. They are written as constant expressions, which follow IEEE 754: `const f64 :: $Inf = 1.0 / 0.0;`, `const f64 :: $NaN = 0.0 / 0.0;` (see [Bindings › Constant expressions](bindings.md)). The runtime provides these (see [Runtime](runtime.md)).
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
  - `$min(T)` and `$max(T)` are available for every integer and floating-point type. For integers they are the smallest and largest value. For floats they are the most negative and most positive finite values; `$min(f64)` is `-$max(f64)`, not the smallest positive value (unlike C's `DBL_MIN`).
  - `$tiny(T)` gives the smallest positive normal value and `$epsilon(T)` the gap above `1.0`; both are available for `f32` and `f64`.
  - All four forms are constant expressions: `const i64 :: $LIMIT = $max(i64) / 2;`.
  - These replace associated constants on primitive types, which do not exist: there is no `impl` on primitive types (see [Types › `impl`](types.md)).

- [ ] Implicit conversions (this list is complete)
  - `uN -> uM` and `iN -> iM` where M > N.
  - `f32 -> f64`.
  - `u8 -> usize`, `u16 -> usize`, `i8 -> isize`, `i16 -> isize`.
  - `char -> rune`.
  - Nothing else converts implicitly: no narrowing, no signedness change (even lossless ones such as `u8 -> i16`), no int-to-float, no float-to-int. `usize` and `isize` convert to nothing.
  - Applied to initialisation, assignment, argument passing, `return`, and the operands of binary arithmetic and comparison. If one operand's type converts implicitly to the other's, it is converted; otherwise mismatched operand types are a compile error.
  - There is no integer promotion: `u8 + u8` has type `u8`.

- [ ] Literals: see Literals. With no expected type, integer literals are `i32`, float literals are `f64` and character literals are `rune`.

- [ ] Integer arithmetic
  - Overflow, including `$min(iN) / -1`, is a program error. Debug builds panic. Release builds wrap (two's complement). A program whose result depends on release-mode wrapping is incorrect; use `$truncate` where wrapping is intended.
  - Division truncates toward zero. `mod(a, p)` gives a remainder with the sign of the dividend; `modulo(a, p)` gives one with the sign of the divisor (see [Runtime](runtime.md)).
  - Integer division and remainder by zero panic in every build mode.

- [ ] Explicit conversions
  - `$cast(T, x)`: value-preserving conversion. Panics in every build mode if the value is not representable.
  - `$saturate(T, x)`: value conversion that clamps to the target's range. NaN converts to 0.
  - `$truncate(T, x)`: integer conversion modulo 2^bits(T). Never panics.
  - `$bitcast(T, x)`: reinterprets bits. Sizes must match. Neither side may be `usize`, `isize` or a pointer; the target may not be `bool`, `char` or `rune`.
  - `$cast` also converts between pointers and `usize` (see [Memory › Pointer conversions](memory.md#pointer-conversions)).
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
  - A function that never returns is marked `$[noreturn]`. A call to it counts as terminating in return-path analysis (see [Statements](statements.md)).
