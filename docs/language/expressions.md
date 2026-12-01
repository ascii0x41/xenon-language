# Expressions

- [ ] Every expression has a compile-time type and is either a place or a value (see [Memory › Places](memory.md#places)).
  - Values: literals, operator results, `$ref` and `$ptr` expressions, ternaries, and calls that do not return a reference.
  - A call that returns a reference is a place: it denotes the referent.
- [ ] Evaluation order is left to right: operands, call arguments, and the elements of array and struct literals. In an assignment the left-hand place is evaluated before the right-hand side. `&&`, `||` and the ternary are the only exceptions (see below).

- [ ] Unary operators `- ~ ! *`
  - `-`: numeric types. `-` on an unsigned type is a compile error.
  - `~`: bitwise NOT, integers only.
  - `!`: `bool` only.
  - `*`: raw-pointer dereference, inside `unsafe` only. `*r` on a reference is a type error.
  - `$ref` and `$ptr` are special forms, not operators (see [Memory](memory.md)).

- [ ] Arithmetic `+ - * /`
  - Both operands are converted to a common type using the implicit conversions (see [Primitives](primitives.md)). If there is none, it is a compile error, so mixed signedness and integer/float mixes are errors.
  - Remainder is provided by the `mod(a, p)` and `modulo(a, p)` runtime functions, matching Fortran's `MOD` and `MODULO`; there is no remainder operator.
    - `mod(a, p)` is the remainder of truncating division: `a - trunc(a / p) * p`. It has the sign of `a`. `mod(7, -3)` is `1`, `mod(-7, 3)` is `-1`.
    - `modulo(a, p)` is the remainder of floored division. It has the sign of `p`. `modulo(7, -3)` is `-2`, `modulo(-7, 3)` is `2`.
    - For unsigned operands the two are identical.
    - Integers: both panic when `p` is zero, in every build mode. `mod($min(iN), -1)` and `modulo($min(iN), -1)` are `0` and do not overflow.
    - Floats, `mod`: the result matches C's `fmod`; a zero result has the sign of `a`.
    - Floats, `modulo`: if `mod(a, p)` is non-zero and its sign differs from `p`'s, the result is `mod(a, p) + p`, rounded; otherwise it is `mod(a, p)`. Because of that rounding, a tiny `a` can produce `p` itself: `modulo(-1.0e-30, 1.0)` is `1.0`.
    - Floats, special cases: if `p` is zero, `a` is infinite, or either operand is NaN, the result is NaN (no panic). If `p` is infinite and `a` finite, `mod(a, p)` gives `a`; `modulo(a, p)` gives `a` when `a` is zero or has `p`'s sign, and `p` otherwise.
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
  - Defined on numeric types (common type), `char`, `rune`, `bool`, `str` (byte contents) and raw pointers (addresses; `*T`, `*mut T` and `*void` mix through the implicit conversions; `nullptr` is accepted).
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
  - `++` and `--` are separate prefix or postfix statements; they are not expressions.

- [ ] Postfix
  - Indexing `a[i]`:
    - arrays: `i` is `usize` (an unsuffixed literal is typed `usize`), bounds-checked, panics when out of range
    - `str`: returns a `u8` (see [`str`](primitives.md))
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
  | 13 | unary `- ~ ! *` | prefix |
  | 14 | `**` | right |
  | 15 | postfix `[]`, `()`, `%` (member), `.` (associated function) | left |

  - Equality and ordering are non-associative: `a < b < c` and `a == b == c` are parse errors.
  - Bitwise operators bind tighter than equality, unlike C: `f & M == E` means `(f & M) == E`.
  - Lexer note: `**` in prefix position is two dereferences (`**p`), and in a type it is a pointer to a pointer (`**T`).
