# Memory

## Places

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

## References and pointers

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
  - May be null, dangling or misaligned only if built that way (see [Pointer conversions](#pointer-conversions)). No automatic dereference: write `*p`.
  - `*p` is a place, mutable only when `p` has type `*mut T`. Every `*p` requires `unsafe`.
  - Postfix operators bind tighter than `*`: write `(*p)%x` for a field of the pointee.
  - Dereferencing a null pointer panics in every build mode, including inside `unsafe`. Dereferencing a dangling or out-of-bounds pointer is undefined behaviour.
  - `**T` is valid. Each layer needs its own `*`.
  - `$ref(*p)` is the explicit way to obtain a reference from a pointer.

## Pointer arithmetic

- [ ] Defined on `*T` and `*mut T`. The result has the same type as the pointer operand.
  - `p + n`, `p - n`, `p += n`, `p -= n`, where `n` is `usize` or `isize`. Moves the address by `n * $sizeof(T)` bytes.
  - `p - q`, where `p` and `q` have the same pointee type, gives an `isize`: the byte distance divided by `$sizeof(T)`. Panics if the byte distance is not a multiple of `$sizeof(T)`.
  - `== != < <= > >=` compare addresses. Both operands must have the same pointee type.
  - `p[i]`, where `i` is `usize` or `isize`, means `*(p + i)`. It requires `unsafe` and is not bounds-checked.
- [ ] Arithmetic is plain address arithmetic: computing any address is defined, and validity matters only when the pointer is dereferenced. Overflow of the address computation follows the integer overflow rules (panic in debug builds, wrap in release builds).
- [ ] Pointer arithmetic does not require `unsafe`. Dereferencing the result does.

## Pointer conversions

- [ ] `$cast(*T, a)` / `$cast(*mut T, a)`: makes a pointer to address `a`.
  - `a` must have type `usize`, so an unsuffixed literal is typed `usize`.
  - Panics if `a` is not a multiple of `$alignof(T)`. For a constant `a` this is a compile error.
  - The target's null address (see [Null](#null)) gives a null pointer.
- [ ] `$cast(usize, p)`: the address of `p`.
- [ ] `$cast(*U, p)` / `$cast(*mut U, p)`: changes the pointee type.
  - Same alignment check as above.
  - Cannot gain mutability: `$cast(*mut U, p)` where `p` is a `*T` is a compile error.
- [ ] `$bitcast`, `$saturate` and `$truncate` do not accept pointers.
- [ ] None of these require `unsafe`; only dereferencing does.
- [ ] Constants may have pointer types:

  ```xenon
  const *mut u32 :: $UART_DATA = $cast(*mut u32, 0x4000_C000);
  ```

## Opaque pointers

- [ ] `*void` and `*mut void` point at memory of unknown type, for FFI and untyped buffers.
  - Cannot be dereferenced, indexed or used in arithmetic. `$sizeof(void)` is a compile error.
  - Implicit: `*T -> *void` and `*mut T -> *mut void` (this gives up capability, so it follows the conversion rule).
  - Back to a typed pointer only with `$cast(*T, p)` / `$cast(*mut T, p)`, which checks alignment. Cannot gain mutability.
  - Comparison and `$cast(usize, p)` work as for other pointers.

## Volatile access

- [ ] `$volatile_read(p)` reads a `T` through `p: *T` or `*mut T`. `$volatile_write(p, v)` writes `v: T` through `p: *mut T`.
  - `T` must be a primitive numeric type.
  - Each call performs exactly one access of `$sizeof(T)` bytes. Volatile accesses are never removed, merged or duplicated, and stay in program order relative to each other.
  - They are not atomic and are not memory barriers. They have no ordering guarantee relative to non-volatile accesses or to other cores.
  - Both require `unsafe`. A null `p` panics.
  - A plain `*p = v` is also valid, but the compiler may remove, merge or reorder ordinary accesses. Use volatile access for memory-mapped hardware.

  ```xenon
  func send(u8 :: byte) {
      unsafe {
          $volatile_write($UART_DATA, byte);
      }
  }
  ```

## Unsafe

- [ ] These operations are allowed only inside an `unsafe { ... }` block:
  - dereferencing a raw pointer (`*p`, `p[i]`), including `$ref(*p)` and `$ptr(*p)`
  - `$volatile_read` and `$volatile_write`
  - calling an `unsafe func` or an `extern` function (see [Foreign functions](foreign-functions.md))
- [ ] Creating pointers, pointer arithmetic, pointer comparison and pointer conversions do not require `unsafe`.
- [ ] An `unsafe` block is an ordinary block: it introduces a scope.
- [ ] `unsafe` disables no checks. Bounds checks, overflow checks, null-dereference checks and cast checks all still apply.
- [ ] `unsafe func` declares a function whose callers must uphold preconditions the compiler cannot check. Its documentation must state them.
- [ ] The body of an `unsafe func` is not implicitly unsafe: unsafe operations inside it still need an `unsafe` block.
- [ ] An `unsafe` block that contains no unsafe operation produces a warning.

## Aliasing

- [ ] Within a call, the location a `&mut T` parameter refers to is not accessed through any other reference parameter of that call. Two locations overlap if they are the same, or one contains the other (`a` and `a%x`).
  - The compiler relies on this for optimisation in every build mode.
  - Passing overlapping places in one call where at least one is `$ref(mut ...)` is a compile error when the compiler can see it, and undefined behaviour otherwise.
  - Raw pointers are exempt: a `*mut T` may alias anything.

## Implicit conversions (this list is complete)

- [ ] `&mut T -> &T`, `*mut T -> *T`, `nulltype -> *T` / `*mut T`.
- [ ] Everything else is rejected, including reference to pointer, pointer to reference, gaining mutability, and `nulltype -> &T`.
- [ ] Rule: a conversion may give up capability, never gain it.

## Null

- [ ] Each target defines a null address. A null pointer holds that address, and `$cast(usize, p)` of a null pointer returns it. On x86-64 Linux it is `0`.
- [ ] Memory at the null address cannot be accessed through a pointer: dereferencing a null pointer always panics.
- [ ] `p == nullptr` and `p != nullptr` are valid for any raw pointer `p`.
- [ ] `nullptr == nullptr` is a compile error (no pointer context; see `nulltype`).

## Fields and return values

- [ ] Struct fields and return values may be references or pointers. The referent must outlive whatever holds it; v0.1 does not check this.

## Memory safety in v0.1

- [ ] Raw pointer dereferences are confined to `unsafe` blocks.
- [ ] Safe code is not yet fully memory-safe: dangling references and aliasing violations are undefined behaviour and are not checked in v0.1.
- [ ] Memory-related checks that are always on, in every build mode and inside `unsafe`: array and `str` bounds checks, null-pointer dereference, pointer alignment in `$cast`.
- [ ] Planned for v0.2: lifetime and dangling-reference detection, and checking of the aliasing rule.
