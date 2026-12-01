# Attributes

- [ ] An attribute is written `$[name]` or `$[name(args)]` on the line(s) directly before a declaration. Several attributes may be stacked, in any order.
- [ ] Attributes attach to items, struct fields and methods. They cannot attach to `module`, `import`, `$if` blocks, parameters or statements. `//!` doc comments are separate tokens and may document `module`, `import` and items, as well as struct fields and methods.
- [ ] Arguments are literals. In v0.1 every attribute argument is a string literal.
- [ ] An unknown attribute, an attribute on a declaration it does not apply to, a wrong argument, and the same attribute twice on one declaration are all compile errors.
- [ ] v0.1 defines exactly three attributes:

## `$[noreturn]`

- [ ] Applies to functions, including `extern` functions. Takes no arguments.
- [ ] Declares that the function never returns to its caller: it panics, exits or loops forever.
- [ ] The return type must be omitted or `void`.
- [ ] A call to it counts as terminating in return-path checking and definite assignment (see [Statements › Termination](statements.md)).
- [ ] For an ordinary function, the compiler checks it: the body must terminate and must not contain `return`. For an `extern` function the compiler trusts it; if the function returns, the behaviour is undefined.

## `$[link_name("symbol")]`

- [ ] Applies to `extern` functions only.
- [ ] Sets the linker symbol the declaration binds to. Without it, the symbol is the declared name.
- [ ] Lets a Xenon name differ from the C name: `$[link_name("sqrt")] extern func c_sqrt(f64 :: n) -> f64;`.
- [ ] The argument must be a non-empty string. Two `extern` declarations with the same symbol are an error.

## `$[layout("C")]`

- [ ] Applies to `type` declarations only. `"C"` is the only argument accepted in v0.1.
- [ ] Without it, the compiler chooses the memory layout and may reorder fields, typically to reduce padding.
- [ ] With it, the layout is exactly what the target's C compiler would give the equivalent `struct`:
  - fields are stored in declaration order
  - each field is placed at the next offset that is a multiple of its alignment, with padding bytes inserted before it as needed
  - the size is rounded up to a multiple of the largest field alignment, so arrays of the type keep every element aligned
  - the type's alignment is its largest field alignment
- [ ] Example on x86-64 Linux:

  ```xenon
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
- [ ] Every field must have a type allowed across the FFI boundary (see [Foreign functions](foreign-functions.md)). A nested struct field must itself be `$[layout("C")]`.
- [ ] An empty `$[layout("C")]` type is an error (C has no empty structs).
- [ ] Padding bytes have unspecified values.
