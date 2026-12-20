#pragma once

// semantic/types/conversions.h
//
// Which conversions exist between types (Conversions in the draft). Pure type
// rules: no values, no target, no diagnostics.
//
//   * implicit_conversion: the complete list of implicit conversions, with the
//     information overload resolution needs to rank them.
//   * compare_conversions: the per-argument ordering from Functions > Overloading.
//   * common_type: the type two operands are converted to (binary operators, ?:).
//   * check_cast: which pairs $cast / $saturate / $truncate / $bitcast accept.
//   * literal helpers: what an unsuffixed literal may become, and its default.
//
// Whether a literal's *value* fits its resolved type is const_value.h's question.

#include <cstdint>
#include <vector>

#include "semantic/types/layout.h"
#include "semantic/types/type_registry.h"
#include "semantic/types/types.h"

namespace xenon::semantic {

// ---------------------------------------------------------------------------
// Reading references
// ---------------------------------------------------------------------------

// Where a `T` is expected, a `&T` or `&mut T` reads its referent. That is not a
// conversion, so operand and common-type rules look at the referent's type.
inline const Type* read_type(const Type* t) {
    if (const RefType* r = as_ref(t)) return r->pointee();
    return t;
}

// ---------------------------------------------------------------------------
// Literals
// ---------------------------------------------------------------------------

// May an unsuffixed literal with this provisional type take `target` from its
// context? {integer} -> any integer, or any float (if the value is exactly
// representable: a value check, not made here); {float} -> any float;
// {character} -> char or rune. An Error target accepts anything.
inline bool literal_accepts(const Type* literal, const Type* target) {
    if (!literal || !target) return false;
    if (is_error(target)) return true;
    switch (literal->kind) {
        case TypeKind::IntLiteral: return is_integer(target) || is_float(target);
        case TypeKind::FloatLiteral: return is_float(target);
        case TypeKind::RuneLiteral:
            return target->kind == TypeKind::Char || target->kind == TypeKind::Rune;
        default: return false;
    }
}

// With no expected type: i32, f64 and rune. Non-literals are returned unchanged.
inline const Type* default_literal_type(const TypeRegistry& registry, const Type* t) {
    if (!t) return nullptr;
    switch (t->kind) {
        case TypeKind::IntLiteral: return registry.primitive(TypeKind::I32);
        case TypeKind::FloatLiteral: return registry.primitive(TypeKind::F64);
        case TypeKind::RuneLiteral: return registry.primitive(TypeKind::Rune);
        default: return t;
    }
}

// Unifies the provisional types of two literals (array elements, operands):
// `[1, 2.5]` is `[2]f64`. nullptr if they cannot share a type.
inline const Type* unify_literal_types(const TypeRegistry& registry, const Type* a, const Type* b) {
    if (!is_literal(a) || !is_literal(b)) return nullptr;
    if (a == b) return a;
    const bool int_float = (a->kind == TypeKind::IntLiteral && b->kind == TypeKind::FloatLiteral) ||
                           (a->kind == TypeKind::FloatLiteral && b->kind == TypeKind::IntLiteral);
    return int_float ? registry.float_literal() : nullptr;
}

// ---------------------------------------------------------------------------
// Implicit conversions
// ---------------------------------------------------------------------------

enum class ConversionKind : uint8_t {
    None,      // no implicit conversion
    Exact,     // same type (or a literal taking its context's type)
    Widening,  // integer or float widening
    Other,     // char->rune, &mut T->&T, nullptr->pointer, and the pointer conversions
};

// Capabilities a pointer or reference conversion gives up. An implicit conversion
// may give one up, never gain one.
inline constexpr uint8_t kGivesUpMutability = 1;
inline constexpr uint8_t kGivesUpPointee = 2;   // the pointee type becomes void

struct Conversion {
    ConversionKind kind = ConversionKind::None;
    unsigned doublings = 0;       // Widening: number of width doublings (u8->u32 is 2)
    bool pointer_sized = false;   // Widening to usize/isize: width depends on the target
    uint8_t gives_up = 0;         // Other: capabilities given up (bit mask above)
    bool reads = false;           // argument_conversion only: a reference is read first (&T used as T)

    bool valid() const { return kind != ConversionKind::None; }
};

namespace detail {

inline unsigned log2_exact(uint64_t v) {
    unsigned n = 0;
    while (v > 1) { v >>= 1; ++n; }
    return n;
}

inline Conversion exact() { return Conversion{ConversionKind::Exact, 0, false, 0}; }
inline Conversion other(uint8_t gives_up) { return Conversion{ConversionKind::Other, 0, false, gives_up}; }

} // namespace detail

// Can a value of type `from` be used where `to` is expected? The list in
// Conversions > Implicit conversions is complete; nothing else converts.
// Involving Error succeeds (no cascading), and a literal type "converts" to any
// type it may take (see literal_accepts) as an exact match.
inline Conversion implicit_conversion(const Type* from, const Type* to) {
    if (!from || !to) return {};
    if (from == to || is_error(from) || is_error(to)) return detail::exact();
    if (is_literal(from)) return literal_accepts(from, to) ? detail::exact() : Conversion{};

    switch (from->kind) {
        case TypeKind::NullType:   // never to a reference, never to anything but a pointer
            return is_ptr(to) ? detail::other(0) : Conversion{};

        case TypeKind::Ref: {      // &mut T -> &T
            const RefType* f = as_ref(from);
            const RefType* t = as_ref(to);
            if (t && f->is_mut() && !t->is_mut() && f->pointee() == t->pointee()) {
                return detail::other(kGivesUpMutability);
            }
            return {};
        }

        case TypeKind::Ptr: {
            const PtrType* f = as_ptr(from);
            const PtrType* t = as_ptr(to);
            if (!t) return {};
            if (!f->is_mut() && t->is_mut()) return {};   // would gain mutability
            uint8_t gives_up = (f->is_mut() && !t->is_mut()) ? kGivesUpMutability : 0;
            if (f->pointee() == t->pointee()) {
                return gives_up ? detail::other(gives_up) : detail::exact();
            }
            if (is_void(t->pointee())) return detail::other(gives_up | kGivesUpPointee);
            return {};   // *void -> *T would gain a type
        }

        case TypeKind::Char:
            return to->kind == TypeKind::Rune ? detail::other(0) : Conversion{};

        case TypeKind::F32:
            return to->kind == TypeKind::F64 ? Conversion{ConversionKind::Widening, 1, false, 0}
                                             : Conversion{};

        default:
            break;
    }

    if (!is_integer(from) || !is_integer(to)) return {};
    if (is_signed_integer(from) != is_signed_integer(to)) return {};   // never changes signedness
    if (is_pointer_sized_integer(from->kind)) return {};               // nothing leaves usize/isize

    const unsigned from_bits = *fixed_integer_bits(from->kind);
    if (is_pointer_sized_integer(to->kind)) {
        // 8- and 16-bit integers fit a pointer-sized integer on every target.
        return from_bits <= 16 ? Conversion{ConversionKind::Widening, 0, true, 0} : Conversion{};
    }
    const unsigned to_bits = *fixed_integer_bits(to->kind);
    if (to_bits <= from_bits) return {};
    return Conversion{ConversionKind::Widening, detail::log2_exact(to_bits / from_bits), false, 0};
}

inline bool can_implicitly_convert(const Type* from, const Type* to) {
    return implicit_conversion(from, to).valid();
}

enum class ConversionOrder : uint8_t { Better, Worse, Equal, Incomparable };

// Compares two conversions of the SAME argument (Functions > Overloading, step
// 3). Exact beats everything else. Widenings compare by doublings, and a widening
// to usize/isize is incomparable with a widening to any other type. Pointer and
// reference conversions compare by what they give up: a strict subset is better,
// so for `*mut T`, `*T` beats `*void` but `*T` and `*mut void` are incomparable.
// A conversion that does not exist is worse than any that does. Reading a
// reference (see argument_conversion) ranks below every conversion that keeps it.
inline ConversionOrder compare_conversions(const Conversion& a, const Conversion& b) {
    if (!a.valid() || !b.valid()) {
        if (!a.valid() && !b.valid()) return ConversionOrder::Equal;
        return a.valid() ? ConversionOrder::Better : ConversionOrder::Worse;
    }
    // Reading a reference ranks below every conversion that keeps it; among reads,
    // the rest of the conversion decides, as if the argument were the referent.
    if (a.reads != b.reads) return a.reads ? ConversionOrder::Worse : ConversionOrder::Better;
    if (a.kind == ConversionKind::Exact || b.kind == ConversionKind::Exact) {
        if (a.kind == b.kind) return ConversionOrder::Equal;
        return a.kind == ConversionKind::Exact ? ConversionOrder::Better : ConversionOrder::Worse;
    }
    if (a.kind == ConversionKind::Widening && b.kind == ConversionKind::Widening) {
        if (a.pointer_sized != b.pointer_sized) return ConversionOrder::Incomparable;
        if (a.pointer_sized || a.doublings == b.doublings) return ConversionOrder::Equal;
        return a.doublings < b.doublings ? ConversionOrder::Better : ConversionOrder::Worse;
    }
    if (a.kind == ConversionKind::Other && b.kind == ConversionKind::Other) {
        if (a.gives_up == b.gives_up) return ConversionOrder::Equal;
        const bool a_subset = (a.gives_up & ~b.gives_up) == 0;
        const bool b_subset = (b.gives_up & ~a.gives_up) == 0;
        if (a_subset) return ConversionOrder::Better;
        if (b_subset) return ConversionOrder::Worse;
        return ConversionOrder::Incomparable;
    }
    // A widening against an "other" conversion cannot arise for one argument.
    return ConversionOrder::Incomparable;
}

// What an argument (or any operand) needs to become `to`: an implicit conversion,
// or, where a `&T` / `&mut T` stands for a `T`, reading the reference and then an
// implicit conversion of the referent (`&u8` to `u16` reads, then widens).
// `reads` marks the second kind; the conversion itself describes the part after the
// read. Passing a `T` where `&T` is expected is not covered: that needs `$ref`.
inline Conversion argument_conversion(const Type* from, const Type* to) {
    Conversion direct = implicit_conversion(from, to);
    if (direct.valid()) return direct;
    const RefType* r = as_ref(from);
    if (!r) return {};
    Conversion inner = implicit_conversion(r->pointee(), to);
    if (!inner.valid()) return {};
    inner.reads = true;
    return inner;
}

// ---------------------------------------------------------------------------
// Common type
// ---------------------------------------------------------------------------

// The type both operands of a binary operator, or both branches of `?:`, are
// converted to; nullptr if there is none (a compile error). References are read
// first. Literals first take the other operand's type. Numbers and characters:
// the one the other converts to. Pointers: same pointee, or one is void; the
// result is void if either is, and mutable only if both are. `nullptr` with a
// pointer gives that pointer. Two `nullptr`s have no common type. An Error
// operand gives Error, silently.
inline const Type* common_type(TypeRegistry& registry, const Type* a, const Type* b) {
    a = read_type(a);
    b = read_type(b);
    if (!a || !b) return nullptr;
    if (is_error(a) || is_error(b)) return registry.error_type();

    if (is_literal(a) && is_literal(b)) return unify_literal_types(registry, a, b);
    if (is_literal(a)) return literal_accepts(a, b) ? b : nullptr;
    if (is_literal(b)) return literal_accepts(b, a) ? a : nullptr;

    if (is_void(a) || is_void(b)) return nullptr;
    if (is_nulltype(a)) return is_ptr(b) ? b : nullptr;
    if (is_nulltype(b)) return is_ptr(a) ? a : nullptr;
    if (a == b) return a;

    const PtrType* pa = as_ptr(a);
    const PtrType* pb = as_ptr(b);
    if (pa && pb) {
        const bool a_void = is_void(pa->pointee());
        const bool b_void = is_void(pb->pointee());
        if (pa->pointee() != pb->pointee() && !a_void && !b_void) return nullptr;
        const Type* pointee = (a_void || b_void) ? registry.void_type() : pa->pointee();
        return registry.ptr(pa->is_mut() && pb->is_mut(), pointee);
    }
    if (can_implicitly_convert(a, b)) return b;
    if (can_implicitly_convert(b, a)) return a;
    return nullptr;
}

// ---------------------------------------------------------------------------
// Explicit conversions
// ---------------------------------------------------------------------------

enum class ExplicitCast : uint8_t { Cast, Saturate, Truncate, Bitcast };

enum class CastVerdict : uint8_t {
    Allowed,
    Disallowed,           // the pair is not in the intrinsic's table
    WouldGainMutability,  // a pointer cast to `*mut` from `*T` or `*void`
};

// Whether the intrinsic accepts the pair, by type alone (Conversions > Explicit
// conversions). The panics, the range checks and the alignment checks are value
// questions: see const_value.h for constants, the backend for run time. The
// operand is read first if it is a reference; an unsuffixed literal operand must
// already have its default type.
inline CastVerdict check_cast(ExplicitCast kind, const Type* from, const Type* to) {
    from = read_type(from);
    if (!from || !to) return CastVerdict::Disallowed;
    if (is_error(from) || is_error(to)) return CastVerdict::Allowed;
    if (is_void(from) || is_nulltype(from) || is_literal(from) || is_void(to) || is_nulltype(to) ||
        is_literal(to)) {
        return CastVerdict::Disallowed;
    }
    // Converting a value to its own type is allowed and does nothing.
    if (from == to) return CastVerdict::Allowed;

    const TypeKind f = from->kind;
    const TypeKind t = to->kind;
    const auto ok = [](bool allowed) { return allowed ? CastVerdict::Allowed : CastVerdict::Disallowed; };

    switch (kind) {
        case ExplicitCast::Cast: {
            if (is_integer(f)) {
                return ok(is_integer(t) || is_float(t) || t == TypeKind::Char || t == TypeKind::Rune ||
                          (f == TypeKind::Usize && t == TypeKind::Ptr));
            }
            if (is_float(f)) return ok(is_integer(t) || is_float(t));
            if (f == TypeKind::Bool) return ok(is_integer(t));
            if (f == TypeKind::Char) return ok(is_integer(t) || t == TypeKind::Rune);
            if (f == TypeKind::Rune) return ok(is_integer(t) || t == TypeKind::Char);
            if (f == TypeKind::Ptr) {
                if (t == TypeKind::Usize) return CastVerdict::Allowed;
                if (t == TypeKind::Ptr) {
                    // Mutability is never gained by a pointer-to-pointer cast.
                    if (as_ptr(to)->is_mut() && !as_ptr(from)->is_mut()) {
                        return CastVerdict::WouldGainMutability;
                    }
                    return CastVerdict::Allowed;
                }
            }
            return CastVerdict::Disallowed;
        }
        case ExplicitCast::Saturate:
            return ok((is_integer(f) && is_integer(t)) || (is_float(f) && (is_integer(t) || is_float(t))));
        case ExplicitCast::Truncate:
            return ok(is_integer(f) && is_integer(t));
        case ExplicitCast::Bitcast: {
            const auto source = [](TypeKind k) {
                return (is_integer(k) && !is_pointer_sized_integer(k)) || is_float(k) ||
                       k == TypeKind::Bool || k == TypeKind::Char || k == TypeKind::Rune;
            };
            const auto target = [](TypeKind k) {
                return (is_integer(k) && !is_pointer_sized_integer(k)) || is_float(k);
            };
            if (!source(f) || !target(t)) return CastVerdict::Disallowed;
            return ok(fixed_size_bytes(f) == fixed_size_bytes(t));
        }
    }
    return CastVerdict::Disallowed;
}

inline bool is_cast_allowed(ExplicitCast kind, const Type* from, const Type* to) {
    return check_cast(kind, from, to) == CastVerdict::Allowed;
}

// The intrinsics that accept the pair, for "did you mean `$truncate`?" messages.
inline std::vector<ExplicitCast> casts_accepting(const Type* from, const Type* to) {
    std::vector<ExplicitCast> result;
    for (ExplicitCast k : {ExplicitCast::Cast, ExplicitCast::Saturate, ExplicitCast::Truncate,
                           ExplicitCast::Bitcast}) {
        if (is_cast_allowed(k, from, to)) result.push_back(k);
    }
    return result;
}

} // namespace xenon::semantic