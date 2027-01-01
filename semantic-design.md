# Xenon semantic analysis: design (before implementation)

Proposed location: `docs/compiler/semantic-design.md`.

This document fixes the structure of the semantic phase before any code exists:
what each layer owns, what the typed AST looks like, what the analyser does in
which order, and what codegen may rely on. It is derived from:

- the frontend grammar (`xenon-0.1.4.ebnf`, the 95b3e6b2 revision),
- `docs-draft.md` (the a324ca74 revision; chapters Conversions, Expressions,
  Statements, Bindings, Types, Functions, Modules, Compiler Toolchain),
- the old `types.h`, which is treated as a source of ideas, not as a base.

Tags: **[SPEC]** the language draft or grammar already says it. **[PROPOSED]** my
recommendation; change it freely. **[OPEN]** needs your decision (collected in
section 14). Section 15 lists places where the grammar and the draft disagree; those
need a ruling before the typed AST nodes they touch are written.

---

## 1. Goals and non-goals

Goals:

1. One definition of every semantic rule, in one place. Nothing after the analyser
   asks "what does this name mean?" or "can X convert to Y?".
2. Codegen consumes a fully resolved, fully typed, explicit program and never
   touches the syntax tree.
3. Every layer is testable without a parser.

Non-goals for v0.1: generics, slices, iterators and `for`, lifetime and aliasing
checks (v0.2), freestanding targets, user-defined environments, operator
overloading (the draft has none).

## 2. Layers and dependencies

```
common/        span, result, diagnostics
astlib/        syntax tree (syntax only: spans, no meaning)
semantic/
  types/         types.h  type_registry.h  layout.h  conversions.h  const_value.h
  symbols/       symbols.h  scope.h
  typed_ast/     typed nodes, factories, dump (for golden tests)
  analyser/      analyser.h  analyser_result.h  passes, expression checker,
                 overload resolution, constant evaluator, intrinsics table
codegen/       typed AST to C source
```

| Layer | May depend on |
|---|---|
| `types` (including `conversions`, `const_value`) | `common` only |
| `symbols` | `types` |
| `typed_ast` | `types`, `symbols` |
| `analyser` | everything above, plus `astlib` |
| `codegen` | `types`, `symbols`, `typed_ast`; never `astlib`, never `analyser` |

[PROPOSED] One CMake library per directory, linked only downward, so an upward
`#include` fails at build time.

[PROPOSED] `intrinsics.h` moves from `types/` into `analyser/`. An intrinsic's typing,
const-evaluation and lowering rules are not facts about types.

## 3. Entry point and data flow

```
analyse(inputs, Target)  ->  result::Output<Program>
```

- `Target` carries `pointer_width` (16, 32 or 64; anything else is an error) and the
  other target-defined values codegen needs (null address, triple). The analyser
  passes `pointer_width` to the `TypeRegistry`; nothing else in `types/` knows about
  targets. A copy of the `Target` is stored in the `Program` for codegen. [PROPOSED]
- Inputs: one parsed AST per source file, each tagged with how it is classified:
  named module (from its `module` line), or global-scope file (no `module` line). The
  environment's `runtime.xe` is passed like any other global-scope file, flagged as
  the runtime. [SPEC]
- [OPEN-2] The environment's `required_functions` (for example
  `i32 | void :: main.main(usize :: argc, **u8 :: argv)`) must also reach the analyser, or the driver
  checks the entry point itself. The draft says the analyser checks it.
- Output: a `Program` (section 9.5) plus diagnostics. `result::Result<T>` is used
  inside passes and `result::Output<...>` for the phase, as elsewhere. Diagnostic
  merging is not implemented in the analyser; it is yours.

## 4. Types (`types/`)

### 4.1 What a type is

A `Type` is an immutable fact about meaning. It is not a symbol, it has no name table
and no method table, and it does not include `astlib`. Kinds [SPEC]:

| Kind | Notes |
|---|---|
| `i8 i16 i32 i64`, `u8 u16 u32 u64` | fixed widths |
| `isize`, `usize` | distinct kinds from every fixed-width integer, even when widths match; width is the target's pointer width, at least 16 bits |
| `f32`, `f64` | IEEE 754 binary32 and binary64 |
| `bool` | 1 byte |
| `char` | 1 byte, values 0 to 127 |
| `rune` | 4 bytes, a Unicode scalar value |
| `str` | read-only view: pointer plus length |
| `void` | only as a function result and as the pointee of a pointer |
| `nulltype` | the type of `nullptr` |
| `Ref(mut, T)` | `T` is never `void` |
| `Ptr(mut, T)` | `T` may be `void` |
| `Array(N, T)` | `N >= 1`, a plain number (already evaluated), `T` any sized type |
| `Struct` | nominal: identity is the declaration, never the field list |

Internal kinds [PROPOSED]:

- `Error`: absorbing. Any operation involving it yields `Error` and reports nothing.
- `IntLiteral`, `FloatLiteral`, `RuneLiteral`: the provisional types of unsuffixed
  literals during checking (the overload rules and the common-type rule need them).
  They never appear in the typed AST; the analyser asserts this.

### 4.2 Identity

- Equality is pointer equality. The `TypeRegistry` interns every type.
- Structural types are keyed by structure: kind, mutability, component pointers, and
  length. Never by display name (the old design keyed by name and would merge two
  `%Point`s from different modules). Structs are keyed by declaration identity.
- `&T`, `&mut T`, `*T`, `*mut T` are four distinct types. [SPEC]

### 4.3 Structs: two phases

1. `create_struct(name, module)` returns an incomplete type, usable behind pointers
   immediately.
2. `complete_struct(fields, layout_attribute)` is called once, after field types are
   resolved.

Fields are stored on the struct type in declaration order: name, type, `pub`, span.
Methods, associated functions and constants are not on the type; they are symbols
(section 5). That is what lets `types/` stay below `symbols/`.

Checks owned by the type layer [SPEC]: direct self-containment is an error
(`%Node` in `%Node`, or `[N]%Node` in `%Node`); recursion through `*%Node` is fine.
Empty structs are allowed and have size 0.

### 4.4 Layout (`layout.h`)

- Computed lazily, cached, only for complete types.
- Sizes: fixed widths as named; `usize`/`isize`/pointers/references use
  `pointer_width`; `str` is two pointer-width words; arrays are `N * size(T)` with
  no padding and the alignment of `T` [SPEC].
- `$[layout("C")]`: declaration order, each field at the next multiple of its
  alignment, padding as C does, no packed layouts in v0.1 [SPEC].
- Default layout: the draft says unspecified and allows reordering [SPEC].
  [OPEN-4] Recommendation: v0.1 keeps declaration order with natural alignment, and
  tests never depend on it.
- `$sizeof` and `$alignof` read this layer, so constant evaluation depends on the
  target. That is fine because the target is an analyser input.

### 4.5 Queries (descriptive, not code)

Kind predicates; integer bit width and signedness (`usize` reports `pointer_width`);
`min`/`max` of an integer type; float properties (`tiny`, `epsilon`, `max`);
`is_sized`; user-facing `to_string` such as `&mut %Particle` (module-qualified when
two types share a name).

### 4.6 Signatures

`Signature` = parameter types + receiver form (`none`, `value`, `&`, `&mut`) +
owning type (for members). Return type and parameter `mut` are not part of it
[SPEC]. Two functions with equal name and signature in the same overload set is a
redeclaration error. A function symbol (section 5) holds: name, signature, return
type, parameter names and `mut` flags, attributes, `pub`, `extern`, declaration span.

## 5. Symbols and scopes (`symbols/`)

### 5.1 Symbols

Kinds: Module, Function (grouped into an `OverloadSet` per name per scope), Type
(wraps a `Type*` and owns the member tables), Constant (ordinary `NAME` or
compile-time `$NAME`), Static, Local (let, parameter, loop variable). A symbol
records: interned name, kind, visibility (`pub`), owning module or file,
declaration span.

[PROPOSED] An ordinary constant is an immutable value available in runtime
expressions; a `$NAME` constant is additionally available to compile-time
contexts. Both require explicit declared types and constant-expression initializers.

[PROPOSED] Symbols do not point at AST nodes. The analyser keeps its own side table
`Symbol* -> ast declaration` for the passes that need to revisit a declaration, so
`symbols/` and `typed_ast/` stay free of `astlib` and codegen cannot reach the AST.
[OPEN-10]

Type member tables (on the Type symbol, per `impl` block, tagged with the module
that wrote the block): methods by name (overload sets), associated functions,
constants. [SPEC] Fields and members share one namespace per type; a clash is a
redeclaration error.

### 5.2 Scopes

| Scope | Holds |
|---|---|
| Global | the `pub` items of all global-scope files, including `runtime.xe`; shared |
| File/module | all items of one file (one file is one module); private items; this file's imports |
| Block | locals of one `{ }`; the function body block also holds the parameters |

[SPEC] Lookup of an unqualified name: block scopes innermost to outermost, then the
current file/module, then the global scope. The first scope that declares the name
wins together with all its overloads; outer declarations are hidden, not merged.
Imported modules are never searched by unqualified lookup. Shadowing across scopes
is allowed; redeclaring in the same scope is an error; a `let` with a parameter's
name in the body's outermost scope is a redeclaration.

A global-scope file's non-`pub` items are private to that file. Its imports apply only
to that file. Two global-scope files may declare same-named `pub` functions; they
form one overload set (identical signatures are an error). Any other duplicate in the
global scope is an error.

### 5.3 Paths (resolved by the analyser, using scopes)

Explicit qualified paths use `.` between module/type/member segments. A path may
contain a `%Type` or end in a `$name`; a `$name` is only last. Plain dotted chains
such as `a.b.f` are also member expressions, so the analyser resolves their first
segment as either a local/value or an imported module before handling later segments.
Module paths resolve against the imports of the current file. [OPEN-6] Because
nested module paths are naming only (`a` and `a.b` can both exist), `a.b.f` is
ambiguous when module `a` also has an item `b`. Recommendation: longest matching
imported module path wins; a clash with an item of the shorter module is an error at
the import.

Value field and method access with `.` and associated members through a type are
resolved after the base type is known. Extension impls: a member of
type `T` is visible from file `F` if it comes from `T`'s own module (subject to
`pub`) or from a module that `F`'s module imports, or from `F`'s own module. Overload
sets never span modules [SPEC], so a name in two different modules' impls of `T` is
an error where the second is declared.

Visibility checks [SPEC]: private by default; `pub` for another module's items plus
an import; a `pub` declaration may not expose a private type.

## 6. Constants (`const_value.h` and the evaluator)

`ConstValue` (data, in `types/`): integer (arbitrary-width integer plus its `Type*`),
float (`f32`/`f64` exactly), bool, char and rune as integers, `str` bytes, struct and
array aggregates, pointer (an address of pointer width, because
`$cast(*T, usize_const)` is a constant expression), and null.

[OPEN-5] Recommendation: use a backend-independent arithmetic layer for integers and
IEEE floating-point values, since the draft requires exact IEEE results without
relying on the C backend's implementation details.

The evaluator (in `analyser/`, since it walks typed expressions) implements [SPEC]:

- Allowed: literals, constants, unary/binary/ternary operators, `$cast`,
  `$saturate`, `$truncate`, `$bitcast`, `$sizeof`,
  `$alignof` (plus `$min`, `$max`, `$tiny`, `$epsilon`), and struct and array literals
  of constants.
- Not allowed: calls, variables, statics, `$ref`, `$ptr`, dereference, volatile access.
- Exactly run-time semantics, except that anything that would panic is a compile
  error in every build mode, and integer overflow is always an error. `&&`, `||` and
  `?:` evaluate only the selected operand. NaN results use the canonical quiet NaN.
- Constants may be used before their declaration at file/module scope (not in function
  bodies). Evaluation is lazy and on demand with an "in progress" marker, so a cycle
  is detected and reported.
- Uses: `const` and `static` initializers, array lengths, item-level `$if` conditions.

The expression checker therefore must be callable at any time in a "constant context",
not only while checking a function body (section 10).

## 7. Conversions (`conversions.h`)

All of this is the draft's Conversions chapter, restated as the interface to build.

- **Implicit conversion table** [SPEC], complete: `uN -> uM` and `iN -> iM` (M > N);
  `u8, u16 -> usize`; `i8, i16 -> isize`; `f32 -> f64`; `char -> rune`;
  `&mut T -> &T`; `*mut T -> *T`; `*T -> *void`; `*mut T -> *mut void`;
  `*mut T -> *void`; `nulltype -> *T` or `*mut T`. Nothing else, including nothing
  from `usize`/`isize`, no signedness change, no int/float, no `rune -> char`.
- `implicit_conversion(from, to)` returns the conversion kind or none. Kinds:
  identity, int widening (with its number of width doublings), to-size-type,
  float widening, char-to-rune, drop-mutability (reference or pointer), drop-pointee-type,
  drop-both, null-to-pointer.
- **Ranking is a partial order, not a number.** `compare(conv_a, conv_b)` returns
  better, worse, equal or incomparable. It has to, because: widening to `usize` is
  incomparable with widening to other types; pointer conversions are ordered by which
  capabilities they give up (`*T` beats `*void` for a `*mut T` argument, but `*T` and
  `*mut void` are incomparable). Overload resolution (rule 4, dominance) needs the
  four-way answer.
- `common_type(a, b)` [SPEC]: numbers and chars use the one that the other converts to
  implicitly; pointers need the same pointee or `void`, take the least capability of
  both; `nullptr` with a pointer gives that pointer; references are read first.
  Unsuffixed literals adopt the other operand's type before the rule applies.
- `check_cast(intrinsic, from, to)` classifies `$cast`, `$saturate`, `$truncate`,
  `$bitcast` as allowed or an error with the reason and the list of intrinsics that
  would accept the pair [SPEC]. It does not fold values (that is the evaluator).
- Literal adoption needs `fits(const_value, type)`, so `conversions` depends on
  `const_value`.
- Reading a reference is not a conversion [SPEC]; it is its own typed-AST node.

## 8. Intrinsics (`analyser/intrinsics`)

A table, one row per `$`-intrinsic, so the checker has no giant `switch`:

| Intrinsic | Arguments | Result | Constant? | Typed node |
|---|---|---|---|---|
| `$sizeof`, `$alignof` | type | `usize` | yes | folded literal |
| `$min`, `$max` | integer or float type | that type | yes | folded literal |
| `$tiny`, `$epsilon` | `f32` or `f64` | that type | yes | folded literal |
| `$cast`, `$saturate`, `$truncate`, `$bitcast` | type, expression | the type | if operand is | `Cast` family |
| `$ref([mut] place)` | place | `&T` or `&mut T` | no | `AddrOf` |
| `$ptr([mut] place)` | place | `*T` or `*mut T` | no | `PtrOf` |

Details [SPEC]: the cast operand has no expected type, so an unsuffixed literal takes
its default type (`i32`, `f64`, `rune`); the one exception is `$cast(*T, a)`, where
`a` is expected to be `usize`. `mut` in `$ref`/`$ptr` requires a mutable place.
`$cast` panics at run time when a value does not fit, and a panic during constant
evaluation is a compile error.

Everything else is ordinary: any other `$name(...)` is a call to a `$`-named function
if one exists, else an unknown-name error. `sqrt`, `mod`, `modulo`, `println`, the
`$PI`-style constants and the extern hooks are all ordinary declarations in
`runtime.xe`; codegen may emit direct C expressions or builtin calls for selected
functions, but the analyser sees plain functions and constants.

[OPEN-11] Members the language defines on built-in types (for example `s.length()` on
`str`) need their own small table. The draft mentions it but I have not seen the list.

## 9. Typed AST (`typed_ast/`)

### 9.1 Principles

- A separate tree, produced by the analyser, because analysis changes the shape of
  the program (below). Not annotations on the syntax tree.
- Every expression node carries: its `Type*` (never provisional, never `Error` in a
  successfully analysed program), its category (place or value, and for places
  whether the place is mutable), and its span. Statements carry spans only.
- Nodes use a `kind` tag and `switch`, with factory functions, like the syntax tree.
- Raw pointers to types and symbols (non-owning). Nodes themselves are owned with the
  same convention as the AST. [PROPOSED]
- Spans are kept: run-time panics (bounds, overflow in debug, null dereference,
  division by zero, `$cast`) and debug info need locations.

### 9.2 What the analyser resolves away

| In the syntax tree | In the typed tree |
|---|---|
| names, paths | resolved `LocalRef`, `ConstRef` / folded constant, `StaticRef`; function names appear only as call targets (there are no function values) |
| `auto` | the concrete type |
| unsuffixed literals, `-literal` | a typed `Literal` with a value (range-checked; `-literal` folded into one value after its type is known) |
| `(expr)` | nothing (parentheses disappear; they mattered only for `-literal` typing) |
| calls | `Call(Function*, args)`; method calls `MethodCall(Function*, receiver, args)` with the receiver form made explicit (by value, `&`, `&mut` borrowed automatically); calls like `%T.f()` are `Call` |
| implicit conversions | explicit `Convert` nodes |
| reading through a reference | explicit `ReadRef` |
| `a op= b`, `x++`, `++x`, `x--`, `--x` | one `CompoundAssign(op, place, value)`; since `++`/`--` are statements, prefix and postfix are the same |
| `$if` | only the selected branch survives (items, statements, fields, members) |
| `unsafe { }` | an ordinary `Block` after the unsafe check |
| intrinsics | `$sizeof` etc. folded to literals; `Cast`, `Bitcast`, `Saturate`, `Truncate` nodes; `AddrOf`, `PtrOf` |
| struct literal | `StructInit` with every field present in declaration order, plus the source order for evaluation (evaluation is left to right as written) [SPEC] |
| array literal | `ArrayInit` with the full array type and element expressions |
| `const` declarations | nothing at run time; the value is substituted where used |

### 9.3 Expression nodes

`Literal`, `LocalRef`, `StaticRef`, `ConstRef`, `FieldAccess(base, field index)`,
`Index(base, index, kind = array | str | raw pointer)` (the kind decides the bounds
check), `Deref` (a place), `AddrOf`, `PtrOf`, `Unary`, `Binary` (operands already
converted to the common type; distinguishes shifts), `PtrArith` (pointer plus or minus integer),
`LogicalAnd`, `LogicalOr` (short-circuit), `Ternary`, `Call`, `MethodCall`,
`Convert`, `ReadRef`, `Cast` family, `StructInit`, `ArrayInit`.

### 9.4 Statement and item nodes

Statements: `Block`, `LocalDecl(Local*, init?)`, `Assign`, `CompoundAssign`,
`ExprStmt` (always a call [SPEC]), `Return`, `Break` and `Continue` (each holding the
loop they target), `If`, `While`, `DoWhile`, and the count-controlled loop.
[OPEN-8] The count loop (`do T :: i in range(start, stop, step)`) cannot get a typed
node until the draft says what `range(...)` is and how the variable's type relates to
it; recommendation: a dedicated `CountLoop(Local*, start, stop, step, body)` node and
`range` handled only in that position.

Functions: `Function(symbol, parameter Locals, body?)`; extern functions have no body.
Items that are not functions (types, constants, statics) are carried as symbols with
`ConstValue`s, since constants and statics are evaluated at compile time [SPEC].

### 9.5 `Program` (the analyser's output)

Owns the `TypeRegistry`, the symbol storage, the typed functions, constants and
statics with their `ConstValue`s, the entry function (`main.main`), and a copy of the
`Target`. Codegen takes `const Program&`.

### 9.6 Invariants codegen may rely on

1. Every type is complete, sized, and neither `Error` nor provisional.
2. Every name is resolved; no `auto`; no `$if`; no parentheses.
3. Every implicit conversion and every reference read is an explicit node.
4. Operand types of each `Binary` are identical (shifts excepted).
5. Every constant is a value; no initialisation code is needed for constants/statics.
6. Calls target one specific function. Overloads are already chosen.
7. Every function body is well formed: non-`void` functions terminate; `break` and
   `continue` sit in loops.

### 9.7 What codegen still decides

Debug versus release arithmetic (panic on overflow versus wrap) from the build
setting; emitting bounds, null and shift checks; name mangling for overloads (owner,
name, interned parameter types); the C ABI lowering for `extern` functions (including
`str` as pointer plus length and `$[layout("C")]` aggregates); `xenon__entry`;
dead-function removal so that unused runtime functions and hooks are not required
[SPEC]. [PROPOSED] The call-graph reachability from the entry function is computed
at the end of the analyser (pass 8) so that rule lives in one place.

## 10. Analyser passes

Each pass states its inputs and what it adds. Errors in one declaration do not stop
the pass; they produce an `Error` type or an invalid symbol that later passes skip.

| # | Pass | What it does |
|---|---|---|
| 0 | Module table | Classify files: named module or global-scope. Errors: duplicate module names, a file listed twice, a user module named `std` or `std.*`, an invalid target. Validate `pointer_width`. |
| 1 | Imports | Resolve every `import` to a module. Errors: unknown module, import cycle (including self). Unused imports are a warning, reported after pass 6. |
| 2 | Declare | Create symbols for types (incomplete), functions (names), constants, statics, in the right scopes. Duplicate and redeclaration checks. Item-level `$if`: see below. |
| 3 | Types | Resolve field types and array lengths (constant evaluation), complete structs, self-containment check, `$[layout("C")]` validation (FFI-allowed field types, nested layout structs, not empty), `pub` may not expose a private type. |
| 4 | Signatures | Resolve parameter and return types and receivers. Build overload sets; duplicate-signature errors; the by-value versus reference receiver mixing error; extension-impl rules; `extern` rules (no overloading, FFI-allowed types, no arrays, no references); attribute validation (`noreturn`, `link_name`, `layout`). |
| 5 | Constants/statics | Force evaluation of everything not yet evaluated (evaluation is also triggered lazily from any pass). Cycle errors. |
| 6 | Bodies | Per function: scopes, expression typing (with an expected type passed down, because literal adoption and `auto` need it), overload resolution, conversions, place/value, mutability, `unsafe` checks, producing typed nodes. |
| 7 | Flow | Termination (return paths), definite assignment, unreachable-code warnings, `break`/`continue` validity, `noreturn` rules. On the typed body. |
| 8 | Program | Check the entry function against the environment's `required_functions`; compute reachability from the entry; assemble the `Program`. |

**Item-level `$if` ordering problem.** A `$if` at item level decides which declarations
exist, but its condition is a constant expression that may name constants. [PROPOSED]
v0.1 rule: a `$if` condition may refer only to constants declared outside any
`$if`. Pass 2 then declares the names outside `$if` first, evaluates the conditions,
and declares the names inside the selected branches (nested `$if`s repeat this). No
fixed-point iteration is needed. [OPEN-3] Also decide whether unselected branches
are type-checked (recommendation: only parsed, not name-resolved, because they may
refer to things that exist only on another target).

**Reusable expression checker.** Constants, array lengths and `$if` conditions require
checking an expression before pass 6. Build the checker as a standalone component
that takes a context (scopes, expected type, constant-only flag), not as a method of
"check function body".

**Overload resolution** is its own unit: input, a set of candidates (name, owner,
receiver form, parameter types) and typed arguments (with provisional literal types);
output, one function or an error (no candidate, or ambiguous, listing the tied
candidates). It implements the six rules in Functions › Overloading plus the receiver
tiers from Types › Methods (a mutable place tries `&mut self` candidates first, then
`&self`; receiver form is never traded against argument conversions). It uses
`conversions` for ranking and `compare` for dominance. It can be tested by building
candidates by hand.

**Independence.** Passes 6 and 7 are per function and share no mutable state except
the registry (interning). Nothing in the design blocks parallelising them later.

## 11. Diagnostics policy

- The `Error` type absorbs: no diagnostics are produced for operations on it.
- One primary diagnostic per root cause, with notes for related locations ("previous
  declaration here", "candidates are ...").
- Messages print types with `to_string`. Overload errors list the candidates. A bad
  cast names the intrinsics that would accept the pair.
- Warnings: unreachable code, unused import, `unsafe` block with no unsafe operation.
- The analyser continues past errors in one function so that other functions are still
  checked. If any error exists, no `Program` is passed to codegen.

## 12. Test plan per layer

- `types`: interning identity (equal inputs give the same pointer; `&T` differs from
  `&mut T`; two `%Point`s from different modules differ), struct completion, layout
  for default and C layouts on 16-, 32- and 64-bit targets, `usize` width.
- `conversions`: a table-driven test of the whole implicit list (positive and
  negative), the partial order including the incomparable cases, `common_type`, and
  `check_cast` against every table in the draft.
- `const_value` / evaluator: the overflow-is-error rule, lazy `&&`/`||`/`?:`, float
  results against known IEEE values, cycles.
- `symbols`/`scope`: lookup order, hiding versus merging, global scope sharing,
  file-private items, extension-impl visibility.
- overload resolution: every example in the draft (`add(1, 2)`, `sqrt(2)`, `g(2)`,
  the `f(a, b)` ambiguity, the receiver tiers) as a hand-built test.
- analyser end to end: `.xe` inputs with expected diagnostics, and a typed-AST dump
  compared against golden files for valid programs.
- codegen contract: a checker that verifies the invariants in 9.6 on every typed
  program the tests produce.

## 13. Order of work

1. `types` (registry, struct creation, layout) and `const_value`, with tests.
2. `conversions`, with tests (independent of 3, can be done in parallel).
3. `symbols` and `scope`, with tests.
4. `typed_ast` with a dump function.
5. The analyser skeleton: passes 0 and 1, then 2.
6. Expression checker, overload resolution, constant evaluator, intrinsics table.
7. Passes 3 to 5, then 6 and 7, then 8.
8. Codegen against `Program`.

Each numbered item is also a natural unit for a Copilot task.

## 14. Open decisions

| # | Decision | Recommendation |
|---|---|---|
| 1 | Rulings on the inconsistencies in section 15 | decide before writing the typed nodes they touch |
| 2 | Does the analyser receive the environment's `required_functions`? | yes, as structured data next to `Target` |
| 3 | `$if` condition scoping; are unselected branches checked? | conditions use only constants outside any `$if`; unselected branches are parsed only |
| 4 | Default struct layout: reorder or not | no reordering in v0.1, documented as unspecified |
| 5 | Arithmetic library for constants | Backend-independent integer and IEEE arithmetic |
| 6 | Path ambiguity between module `a.b` and item `b` of module `a` | longest imported module prefix wins; error on a clash |
| 7 | Names: interned ids or owned `std::string` | interned ids, decided once for symbols and nodes |
| 8 | What `range(...)` is, and the count-loop typed node | a dedicated `CountLoop` node |
| 9 | Keep `CompoundAssign` or lower it | keep (the place must be evaluated once) |
| 10 | Symbol to AST link | a side table in the analyser, not pointers in `symbols/` |
| 11 | Members defined on built-in types (`str`) | a small table; list needed |
| 12 | Static functions, static bindings and constants in `impl` | the draft says unsettled; the symbol model supports them either way |

## 15. Inconsistencies found between the grammar and the draft

These affect the typed AST and must be ruled on. The grammar is what the parser
accepts today; the draft is what the language is meant to be.

| # | Grammar | Draft |
|---|---|---|
| a | `++` and `--` in prefix and postfix statement form | "There is no `++` or `--`" (Expressions › Assignment); the statement list also omits `do`-`while`, the count `do` loop, `$if` |
| b | struct literals: named fields only | named and positional (Literals › Struct literals) |
| c | `impl` members: methods only (no `static` modifier, no `static`/`const` members) | `static func`, static bindings and constants in `impl` (Types), while Bindings says they are not settled |
| d | `builtin_type` has no `void` or `nulltype` | both are used as types (`*void`, `-> void`, `nulltype`) |
| e | `param` has no `mut`; `self_param` has no `mut self` | `[mut] T :: name` and receiver `mut self` |
| f | no unary `+` | unary `+ - ~ ! *` |
| g | one non-associative comparison level (`== != < <= > >=`) | two levels: equality, then ordering |

## 16. What changes from the old `types.h`

| Old | New |
|---|---|
| `Type : Symbol`, with method and operator tables | `Type` is data only; members live in `symbols/` |
| interning by display name | interning by structure; structs by declaration identity |
| global mutable `WORD_SIZE` | registry state from `Target.pointer_width` |
| `OperatorKind`, operator tables | removed (no operator overloading in the draft) |
| `Function` with `Parameter{name,type,mut}` | function symbol + `Signature` (types only) |
| builtin set `CPLX128`, `STRING`, `SIZE`, 4-byte `char`, dynamic arrays | the kinds in 4.1 |
| `BuiltinType::kind` hiding `Type::kind` | one kind tag per type |
| `initialise_builtin_types(Scope&)`, `can_implicitly_convert` on the registry | the analyser registers builtin symbols; conversions live in `conversions.h` |
| `#include "ast/astlib.h"` | `types/` does not include the syntax tree |
