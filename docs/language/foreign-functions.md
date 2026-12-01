# Foreign functions

- [ ] `extern func name(params) [-> T];` declares a function implemented outside Xenon. It has no body and uses the target's C calling convention.
  - `$[link_name("symbol")]` sets the linker symbol. Without it, the symbol is the declared name.
  - Calling an `extern` function requires `unsafe`: the compiler cannot check what it does.
  - `extern` functions may be `pub`. They cannot be overloaded (each is one symbol) and cannot be members of an `impl`.
  - `$[noreturn]` may be applied to an `extern` function. The compiler trusts it; if the function returns, the behaviour is undefined.
  - C variadic functions (`printf`) cannot be declared in v0.1.
  - Calls go one way only in v0.1: Xenon can call C, but C cannot call Xenon (no exported functions, no callbacks; there are no function pointer types).
  - To expose a foreign function safely, wrap it in an ordinary function with an `unsafe` block, keeping the `extern` declaration private (see [Runtime](runtime.md) for examples).

  ```xenon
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

  - The toolchain provides a C header defining `XenonChar` and `XenonRune`.
  - Arrays have the same layout as in C: `[N]T` is `T arr[N]`. They may be fields of `$[layout("C")]` types (C passes such structs by value, array included) and may sit behind a pointer. An array cannot be an `extern` parameter or return type, because C cannot pass or return arrays by value (an array parameter in C is really a pointer).
- [ ] Values coming back from C are checked against Xenon's guarantees:
  - A returned `bool` must be 0 or 1, a returned `char` at most 127, and a returned `rune` a Unicode scalar value. Anything else panics, in every build mode.
  - A returned `$[layout("C")]` struct is checked the same way, field by field, including nested structs and array elements.
  - Values read through a pointer are not checked: if C wrote an invalid `bool`, `char` or `rune` to memory, reading it is undefined behaviour (such reads already require `unsafe`).
- [ ] Not allowed: references, arrays as parameters or return values, `str` as a return type, and user-defined types without `$[layout("C")]` by value.

## User-defined types

- [ ] **By value.** A `$[layout("C")]` type may be passed to and returned from `extern` functions by value. It is passed exactly as the target's C ABI passes the equivalent `struct`, which may be in registers or through a hidden pointer depending on its size and the target.

  ```xenon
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

    ```xenon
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

  ```xenon
  // Xenon
  $[link_name("xenon__panic")]
  extern func rt_panic(str :: message);
  ```

  ```c
  /* C */
  void xenon__panic(const uint8_t *bytes, size_t length);
  ```
