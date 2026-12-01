# Literals

- [ ] Untyped literals
  - A literal without a suffix starts with a provisional type: `{integer}`, `{float}` or `{character}`. The provisional type is resolved from the expected type: the declared type in `let`, a parameter type, the return type, the other operand of a binary operator, an array's element type or a struct field's type.
    - `{integer}` becomes any integer type, or any float type if the value is exactly representable in it (`let f64 :: x = 1;`).
    - `{float}` becomes any float type. It never becomes an integer type.
    - `{character}` becomes `char` or `rune`.
  - With no expected type, the defaults are `i32`, `f64` and `rune`. `let auto :: x = 1;` gives `x` the type `i32`.
  - Literals take their type from context before any operator is evaluated, so the same expression can mean different things:

    ```xenon
    let f64  :: h = 1 / 2;   // both literals become f64: 0.5
    let auto :: k = 1 / 2;   // both literals default to i32: 0
    ```

  - Write float values as float literals. `/` with two unsuffixed integer literals that become a float type produces a warning suggesting `1.0 / 2.0`.
  - This leniency is for literals only. A variable of integer type never converts to a float implicitly (see [Primitives › Implicit conversions](primitives.md)).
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
  - Escapes: `\n \t \r \0 \\ \' \" \xHH \u{…}` (`\xHH` has exactly two hexadecimal digits; `\u{…}` has 1–6).
  - Type `char` or `rune` from context; `rune` by default. In a `char` context the value must be at most U+007F, so `let char :: c = 'é';` is an error.
  - Errors: `''`, `'ab'`, a surrogate, a value above U+10FFFF, a bare newline.

- [ ] String literals
  - Double quotes, UTF-8, the same escapes as character literals. The result must be valid UTF-8, so `"\u{D800}"` is an error.
  - The type is always `str`.
  - Not a place: `$ref("hello")` is an error.

- [ ] `true`, `false` and `nullptr`.

- [ ] Array literals
  - Untyped: `[1, 2, 3]`. The element count determines the array length; the element type comes from an expected array type or the elements' resolved types.
  - Typed: `[3]i32 { 1, 2, 3 }`. The explicit type supplies the length and element type; the number of values must match the length.
  - Both forms require at least one element and allow a trailing comma. An empty array literal is not supported.
  - For example, `let [3]i32 :: a = [1, 2, 3];` takes its element type from the declaration, while `let auto :: b = [1, 2, 3];` defaults the unsuffixed elements to `i32`.

- [ ] Struct literals
  - Named fields only: `%Point { x: 1, y: 2 }`, in any order.
  - Every field must be initialised exactly once. A missing field is a compile error.
  - Only fields accessible from the current module may be initialised. A type with any private field can therefore only be built in its own module; elsewhere, use a public constructor such as `%Age.init(42)`.
  - `T { … }` is for struct types only: `usize { 42 }` is an error. Write `42usize` or `$cast(usize, x)`.

- [ ] TODO: semantic-analysis checklist for literals (from `literals.md` §10).
