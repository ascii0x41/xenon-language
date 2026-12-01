# Runtime

- [ ] `runtime.xe` is a global-scope file supplied by the selected environment (see [Modules › Global scope](modules.md#global-scope)). Its `pub` items are visible in every module without an import.
- [ ] Its contents are defined by each environment and are provisional. The `xenon` environment provides:
  - **Constants:** `$NaN`, `$Inf`, `$NegInf` (`f64`) and `$NaN32`, `$Inf32`, `$NegInf32` (`f32`). `$NaN` and `$NaN32` are the canonical quiet NaN (see [Bindings › Constant expressions](bindings.md)).
  - **`panic(str)`:** `$[noreturn]`. Reports the message in an environment-defined way and terminates the program with a non-zero exit status. There is no unwinding. Every panic the spec describes (bounds checks, overflow in debug builds, failed `$cast`, and so on) behaves this way.
  - **`exit(i32)`:** `$[noreturn]`. Terminates the program with the given exit status.
  - **`assert(bool, str)`:** panics with the message when the condition is `false`, in every build mode.
  - **`print(str)`:** writes the string's bytes to standard output, unchanged. No newline is added.
  - **`println(str)`:** `print`, followed by `"\n"`. The newline is always `\n`, on every target.
  - **`abs`:** overloads for `i8`, `i16`, `i32`, `i64`, `isize`, `f32` and `f64`. Integer `abs` of `$min(iN)` overflows (see [Primitives › Integer arithmetic](primitives.md)). Float `abs` clears the sign bit, as IEEE 754 specifies, so `abs(-0.0)` is `0.0` and NaN stays NaN.
  - **`mod` and `modulo`:** overloads for every integer type and `f32`/`f64`. They match Fortran `MOD` and `MODULO` respectively; they are functions, not operators.
  - **`sqrt`:** `f32` and `f64` overloads, correctly rounded, as IEEE 754 requires.
  - **`exp`:** `f32` and `f64` overloads. Accuracy is implementation-defined and must be documented, as for `float ** float`.
  - **`is_nan`, `is_inf`, `is_finite`:** `f32` and `f64` overloads. Classify by bit pattern, so they are exact and never raise a floating-point exception. `is_inf` is true for both infinities. `is_finite` is false for NaN and both infinities.
- [ ] The runtime has no `pow`: use `**`.
