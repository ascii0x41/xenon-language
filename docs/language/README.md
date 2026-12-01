# Xenon Language Reference (draft)

- Xenon is a modern, high-performance programming language for scientific computing, numerical engineering, embedded systems and hardware-oriented software.
- Design principles: explicit over implicit; predictable numerics; fail loudly at compile time.
- Non-goals: source compatibility with other languages, transpilation, a garbage-collected runtime, relaxed floating-point modes.
  - There is no "fast-math" mode, compiler flag or attribute, and there never will be. No build setting may permit reassociation, implicit contraction, flushing of subnormals, or ignoring NaN, infinity or signed zero. The same source gives the same bits on every target, at every optimisation level, in every build mode.
- Mental model: a program is a set of modules, one `.xe` file per module. Execution begins at a function the selected environment requires (`main.main` for the `xenon` environment).

## Chapters
- [Primitives](primitives.md)
- [Literals](literals.md)
- [Memory](memory.md)
- [Expressions](expressions.md)
- [Statements](statements.md)
- [Bindings](bindings.md)
- [Types](types.md)
- [Functions](functions.md)
- [Modules](modules.md)
- [Attributes](attributes.md)
- [Foreign functions](foreign-functions.md)
- [Runtime](runtime.md)
