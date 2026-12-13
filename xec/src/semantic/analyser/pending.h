#pragma once

// semantic/analyser/pending.h
//
// Late construction of literal-only expressions.
//
// An unsuffixed literal has no type of its own: its context decides (`let f64 ::
// h = 1 / 2;` makes both literals f64, `let auto :: k = 1 / 2;` makes them i32).
// But the checker meets the literal before the context. Instead of building a
// node and patching its type later, the checker returns a Pending: a recipe that
// builds the final typed nodes once the type is known. So a typed node never has
// a provisional type, and nodes stay immutable.
//
//   Checked   what checking an expression returns: either a finished typed node
//             or a Pending (a literal-only expression, or `nullptr`).
//   coerce    makes a Checked fit a target type, inserting the implicit
//             conversion node or building the pending expression at that type.
//   Pending   `build(type)` makes the nodes; `check(type)` only asks whether that
//             would succeed (used for overload viability: `add(300, 1)` with
//             u8/u16 overloads asks the literal "can you be a u8?" without
//             building anything).
//
// Pending covers the scalar cases: literals, `nullptr`, unary and binary
// operators over them, shifts, `**`, and `?:` with literal branches. Array
// literals without an expected type are finalised by the checker from their
// elements (unify, then default); an array *argument* cannot yet be left pending
// across overload candidates. [Limitation]
//
// Builds never report anything: a failure is a BuildError the analyser turns
// into a diagnostic. A target of Error type is absorbed silently (no node, no
// error).

#include <cerrno>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "semantic/typed_ast/typed_ast.h"

namespace xenon::semantic {

// What a literal needs to know about the target to build itself.
struct LiteralEnv {
    const TypeRegistry* registry = nullptr;
    unsigned pointer_width = 64;
};

enum class BuildErrorKind : uint8_t {
    None,
    NotAccepted,       // this literal can never become the target type
    OutOfRange,        // integer or char value does not fit the target
    InexactFloat,      // integer literal not exactly representable in the float target
    FloatOutOfRange,   // float literal beyond the finite range of the target
    FloatUnderflow,    // non-zero float literal that rounds to zero
    InvalidOperation,  // the operator is not defined on the resolved type
    NoDefault,         // `nullptr` with no pointer context
};

struct BuildError {
    BuildErrorKind kind = BuildErrorKind::None;
    source::Span span{};   // the offending literal or operator
    bool ok() const { return kind == BuildErrorKind::None; }
};

struct BuildResult {
    tast::ExprPtr node;   // null on error, when only checking, or when the target was Error
    BuildError error;
};

// ---------------------------------------------------------------------------
// Pending
// ---------------------------------------------------------------------------

struct Pending {
    // {integer}, {float}, {rune}, or nulltype (for `nullptr`).
    const Type* provisional = nullptr;
    // Set for a bare integer literal (negation applied), so `-128i8`-style values
    // are range-checked as written.
    std::optional<IntValue> literal_value;
    source::Span span{};
    // build(type, construct): with construct == false, validate only.
    std::function<BuildResult(const Type*, bool)> build_fn;

    // Kind level only: can this ever become `target`? The value may still not fit.
    bool can_become(const Type* target) const {
        if (!target || !provisional) return false;
        if (is_error(target)) return true;
        if (is_nulltype(provisional)) return is_ptr(target);
        return literal_accepts(provisional, target);
    }

    // Would building at `target` succeed? Cheap enough to call per overload
    // candidate; builds nothing.
    BuildError check(const Type* target) const {
        if (!can_become(target)) return {BuildErrorKind::NotAccepted, span};
        return build_fn(target, false).error;
    }

    // Builds the nodes. A pending expression that captured an already-built
    // sub-node (`?:`'s condition) may be built for real only once; `check` can be
    // called any number of times.
    BuildResult build(const Type* target) const {
        if (!can_become(target)) return {nullptr, {BuildErrorKind::NotAccepted, span}};
        return build_fn(target, true);
    }
};

namespace detail {

inline BuildResult build_error(BuildErrorKind kind, source::Span span) { return {nullptr, {kind, span}}; }

inline BuildResult build_node(bool construct, tast::ExprPtr node) {
    return {construct ? std::move(node) : nullptr, {}};
}

// A literal-only subtree builds "ok" without a node when the target is Error.
inline bool absorbed(const Type* target) { return is_error(target); }

inline bool has_nonzero_digit(const std::string& text) {
    for (char c : text) {
        if (c == 'e' || c == 'E') break;
        if (c >= '1' && c <= '9') return true;
    }
    return false;
}

inline bool op_allowed(tast::BinaryOp op, const Type* t) {
    switch (op) {
        case tast::BinaryOp::Add: case tast::BinaryOp::Sub: case tast::BinaryOp::Mul: case tast::BinaryOp::Div:
            return is_numeric(t);
        case tast::BinaryOp::BitAnd: case tast::BinaryOp::BitOr: case tast::BinaryOp::BitXor:
        case tast::BinaryOp::Shl: case tast::BinaryOp::Shr:
            return is_integer(t);
        default:
            return false;
    }
}

} // namespace detail

// ---------------------------------------------------------------------------
// Literals
// ---------------------------------------------------------------------------

// An unsuffixed integer literal. (A suffixed one has a concrete type: the checker
// builds its Const directly with fits_integer.)
inline Pending int_literal(const LiteralEnv& env, source::Span span, IntValue value) {
    Pending p;
    p.provisional = env.registry->int_literal();
    p.literal_value = value;
    p.span = span;
    p.build_fn = [env, span, value](const Type* t, bool construct) -> BuildResult {
        if (detail::absorbed(t)) return {};
        if (is_integer(t)) {
            if (!fits_integer(value, t, env.pointer_width)) return detail::build_error(BuildErrorKind::OutOfRange, span);
            return detail::build_node(construct, tast::make<tast::Const>(span, ConstValue::of_integer(t, value)));
        }
        // `let f64 :: x = 1;` is fine when the value is exact.
        if (!detail::int_exact_in_float(value, t->kind)) return detail::build_error(BuildErrorKind::InexactFloat, span);
        return detail::build_node(construct, tast::make<tast::Const>(
            span, ConstValue::of_float_bits(t, detail::int_to_float_bits(t->kind, value))));
    };
    return p;
}

// An unsuffixed float literal. `text` is the cleaned decimal text (digits, '.',
// exponent; no underscores, no sign). It is parsed straight into the target type,
// so an f32 literal rounds once, not twice.
inline Pending float_literal(const LiteralEnv& env, source::Span span, std::string text) {
    Pending p;
    p.provisional = env.registry->float_literal();
    p.span = span;
    p.build_fn = [span, text = std::move(text)](const Type* t, bool construct) -> BuildResult {
        if (detail::absorbed(t)) return {};
        uint64_t bits = 0;
        bool is_inf = false;
        bool is_zero = false;
        if (t->kind == TypeKind::F32) {
            const float f = std::strtof(text.c_str(), nullptr);
            uint32_t b;
            std::memcpy(&b, &f, sizeof b);
            bits = b;
            is_inf = std::isinf(f);
            is_zero = f == 0.0f;
        } else {
            const double d = std::strtod(text.c_str(), nullptr);
            std::memcpy(&bits, &d, sizeof bits);
            is_inf = std::isinf(d);
            is_zero = d == 0.0;
        }
        if (is_inf) return detail::build_error(BuildErrorKind::FloatOutOfRange, span);
        if (is_zero && detail::has_nonzero_digit(text)) return detail::build_error(BuildErrorKind::FloatUnderflow, span);
        return detail::build_node(construct, tast::make<tast::Const>(span, ConstValue::of_float_bits(t, bits)));
    };
    return p;
}

// An unsuffixed character literal; `cp` is a valid Unicode scalar value.
inline Pending rune_literal(const LiteralEnv& env, source::Span span, uint32_t cp) {
    Pending p;
    p.provisional = env.registry->rune_literal();
    p.span = span;
    p.build_fn = [span, cp](const Type* t, bool construct) -> BuildResult {
        if (detail::absorbed(t)) return {};
        if (t->kind == TypeKind::Char && !is_char_value(cp)) return detail::build_error(BuildErrorKind::OutOfRange, span);
        return detail::build_node(construct, tast::make<tast::Const>(span, ConstValue::of_code_point(t, cp)));
    };
    return p;
}

// `nullptr`: becomes a NullPtr of whichever pointer type its context gives.
inline Pending nullptr_literal(const LiteralEnv& env, source::Span span) {
    Pending p;
    p.provisional = env.registry->null_type();
    p.span = span;
    p.build_fn = [span](const Type* t, bool construct) -> BuildResult {
        if (detail::absorbed(t)) return {};
        return detail::build_node(construct, tast::make<tast::NullPtr>(span, t));
    };
    return p;
}

// ---------------------------------------------------------------------------
// Operators over pending operands
// ---------------------------------------------------------------------------

// Unary `-`. A bare integer literal is negated as written so `-128` fits i8.
// nullopt if the operand cannot be negated (rune, nullptr).
inline std::optional<Pending> negate(const LiteralEnv& env, const Pending& a, source::Span span) {
    if (!is_literal(a.provisional) || a.provisional->kind == TypeKind::RuneLiteral) return std::nullopt;
    if (a.literal_value) return int_literal(env, span, a.literal_value->negated());
    Pending p;
    p.provisional = a.provisional;
    p.span = span;
    p.build_fn = [a, span](const Type* t, bool construct) -> BuildResult {
        if (detail::absorbed(t)) return {};
        if (!(is_signed_integer(t) || is_float(t))) return detail::build_error(BuildErrorKind::InvalidOperation, span);
        BuildResult inner = a.build_fn(t, construct);
        if (!inner.error.ok() || (construct && !inner.node)) return inner;
        return detail::build_node(construct, tast::make<tast::Unary>(span, t, tast::UnaryOp::Neg, std::move(inner.node)));
    };
    return p;
}

inline std::optional<Pending> bit_not(const Pending& a, source::Span span) {
    if (!a.provisional || a.provisional->kind != TypeKind::IntLiteral) return std::nullopt;
    Pending p;
    p.provisional = a.provisional;
    p.span = span;
    p.build_fn = [a, span](const Type* t, bool construct) -> BuildResult {
        if (detail::absorbed(t)) return {};
        if (!is_integer(t)) return detail::build_error(BuildErrorKind::InvalidOperation, span);
        BuildResult inner = a.build_fn(t, construct);
        if (!inner.error.ok() || (construct && !inner.node)) return inner;
        return detail::build_node(construct, tast::make<tast::Unary>(span, t, tast::UnaryOp::BitNot, std::move(inner.node)));
    };
    return p;
}

// `+ - * /` and `& | ^` over two pending operands: both take the same type, so the
// result is pending too. nullopt if the operands cannot share a type (rune,
// nullptr, or an int/rune mix).
inline std::optional<Pending> arith(const LiteralEnv& env, tast::BinaryOp op, const Pending& a, const Pending& b,
                                    source::Span span) {
    if (op == tast::BinaryOp::Pow || op == tast::BinaryOp::Shl || op == tast::BinaryOp::Shr || tast::is_comparison(op)) {
        return std::nullopt;
    }
    const Type* unified = unify_literal_types(*env.registry, a.provisional, b.provisional);
    if (!unified || unified->kind == TypeKind::RuneLiteral) return std::nullopt;
    Pending p;
    p.provisional = unified;
    p.span = span;
    p.build_fn = [a, b, op, span](const Type* t, bool construct) -> BuildResult {
        if (detail::absorbed(t)) return {};
        if (!detail::op_allowed(op, t)) return detail::build_error(BuildErrorKind::InvalidOperation, span);
        BuildResult l = a.build_fn(t, construct);
        if (!l.error.ok()) return l;
        BuildResult r = b.build_fn(t, construct);
        if (!r.error.ok()) return r;
        if (construct && (!l.node || !r.node)) return {};
        return detail::build_node(construct, tast::make<tast::Binary>(span, t, op, std::move(l.node), std::move(r.node)));
    };
    return p;
}

// `<<` and `>>`: the result has the left operand's type, the count is any
// integer; an unconstrained literal count is an i32.
inline std::optional<Pending> shift(const LiteralEnv& env, tast::BinaryOp op, const Pending& a, const Pending& b,
                                    source::Span span) {
    if (op != tast::BinaryOp::Shl && op != tast::BinaryOp::Shr) return std::nullopt;
    if (a.provisional->kind != TypeKind::IntLiteral || b.provisional->kind != TypeKind::IntLiteral) return std::nullopt;
    Pending p;
    p.provisional = a.provisional;
    p.span = span;
    const Type* count_type = env.registry->primitive(TypeKind::I32);
    p.build_fn = [a, b, op, span, count_type](const Type* t, bool construct) -> BuildResult {
        if (detail::absorbed(t)) return {};
        if (!is_integer(t)) return detail::build_error(BuildErrorKind::InvalidOperation, span);
        BuildResult l = a.build_fn(t, construct);
        if (!l.error.ok()) return l;
        BuildResult r = b.build_fn(count_type, construct);
        if (!r.error.ok()) return r;
        if (construct && (!l.node || !r.node)) return {};
        return detail::build_node(construct, tast::make<tast::Binary>(span, t, op, std::move(l.node), std::move(r.node)));
    };
    return p;
}

// `**`: operands are not converted to a common type. An integer exponent that is
// still a literal is an i32; a float exponent shares the base's float type.
inline std::optional<Pending> power(const LiteralEnv& env, const Pending& base, const Pending& exponent,
                                    source::Span span) {
    if (base.provisional->kind == TypeKind::RuneLiteral || is_nulltype(base.provisional)) return std::nullopt;
    if (exponent.provisional->kind != TypeKind::IntLiteral && exponent.provisional->kind != TypeKind::FloatLiteral) {
        return std::nullopt;
    }
    const bool float_exponent = exponent.provisional->kind == TypeKind::FloatLiteral;
    Pending p;
    p.provisional = float_exponent ? env.registry->float_literal() : base.provisional;
    p.span = span;
    const Type* i32 = env.registry->primitive(TypeKind::I32);
    p.build_fn = [base, exponent, float_exponent, span, i32](const Type* t, bool construct) -> BuildResult {
        if (detail::absorbed(t)) return {};
        if (!(is_integer(t) || is_float(t)) || (float_exponent && !is_float(t))) {
            return detail::build_error(BuildErrorKind::InvalidOperation, span);
        }
        BuildResult l = base.build_fn(t, construct);
        if (!l.error.ok()) return l;
        BuildResult r = exponent.build_fn(float_exponent ? t : i32, construct);
        if (!r.error.ok()) return r;
        if (construct && (!l.node || !r.node)) return {};
        return detail::build_node(construct, tast::make<tast::Binary>(span, t, tast::BinaryOp::Pow, std::move(l.node),
                                                                      std::move(r.node)));
    };
    return p;
}

// `c ? a : b` with two pending branches and an already-built bool condition. The
// result is pending too. May be built for real only once (it owns `condition`).
inline std::optional<Pending> conditional(const LiteralEnv& env, tast::ExprPtr condition, const Pending& a,
                                          const Pending& b, source::Span span) {
    const Type* unified = unify_literal_types(*env.registry, a.provisional, b.provisional);
    if (!unified) return std::nullopt;
    auto slot = std::make_shared<tast::ExprPtr>(std::move(condition));
    Pending p;
    p.provisional = unified;
    p.span = span;
    p.build_fn = [slot, a, b, span](const Type* t, bool construct) -> BuildResult {
        if (detail::absorbed(t)) return {};
        BuildResult l = a.build_fn(t, construct);
        if (!l.error.ok()) return l;
        BuildResult r = b.build_fn(t, construct);
        if (!r.error.ok()) return r;
        if (!construct) return {};
        if (!l.node || !r.node || !*slot) return {};
        return detail::build_node(true, tast::make<tast::Cond>(span, t, std::move(*slot), std::move(l.node), std::move(r.node)));
    };
    return p;
}

// ---------------------------------------------------------------------------
// Checked and coerce
// ---------------------------------------------------------------------------

// What checking an expression returns.
class Checked {
public:
    static Checked concrete(tast::ExprPtr node) {
        Checked c;
        c.node_ = std::move(node);
        return c;
    }
    static Checked pending(Pending p) {
        Checked c;
        c.pending_ = std::move(p);
        return c;
    }

    bool is_pending() const { return pending_.has_value(); }
    // The concrete type, or for a pending expression its provisional type.
    const Type* type() const { return pending_ ? pending_->provisional : node_ ? node_->type : nullptr; }
    source::Span span() const { return pending_ ? pending_->span : node_ ? node_->span : source::Span{}; }

    const Pending& pending_value() const { return *pending_; }
    tast::ExprPtr take_node() { return std::move(node_); }

private:
    tast::ExprPtr node_;
    std::optional<Pending> pending_;
};

enum class CoerceError : uint8_t {
    None,           // success (or absorbed: see CoerceResult::node)
    NoConversion,   // no implicit conversion from the value's type to the target
    Build,          // a pending expression could not become the target; see build_error
};

struct CoerceResult {
    tast::ExprPtr node;   // null on error, or when the target was Error (absorbed)
    CoerceError error = CoerceError::None;
    BuildError build_error;
    bool ok() const { return error == CoerceError::None; }
};

// Makes `value` usable where `target` is expected: the implicit-conversion rules,
// reading a reference where its referent type is expected, and building a pending
// literal expression at `target`.
inline CoerceResult coerce(Checked value, const Type* target) {
    if (value.is_pending()) {
        BuildResult r = value.pending_value().build(target);
        if (!r.error.ok()) return {nullptr, CoerceError::Build, r.error};
        return {std::move(r.node), CoerceError::None, {}};
    }

    tast::ExprPtr node = value.take_node();
    if (!node || !target) return {nullptr, CoerceError::NoConversion, {}};
    Conversion how = implicit_conversion(node->type, target);
    if (!how.valid()) {
        // Reading a reference is not a conversion, but it lets a `&T` stand for a `T`.
        if (const RefType* r = as_ref(node->type)) {
            const Conversion inner = implicit_conversion(r->pointee(), target);
            if (inner.valid()) {
                const source::Span span = node->span;
                node = tast::make<tast::ReadRef>(span, r->pointee(), std::move(node));
                how = inner;
            }
        }
    }
    if (!how.valid()) return {nullptr, CoerceError::NoConversion, {}};
    if (how.kind == ConversionKind::Exact || is_error(target)) return {std::move(node), CoerceError::None, {}};
    const source::Span span = node->span;
    return {tast::make<tast::Convert>(span, target, how, std::move(node)), CoerceError::None, {}};
}

// For a context that gives no type (`let auto`, an array literal's elements, a
// cast operand): a pending expression takes its default (i32, f64, rune). A bare
// `nullptr` has none and fails with NoDefault.
inline CoerceResult finalize_default(Checked value, const TypeRegistry& registry) {
    // Read what is needed before `value` is moved into coerce().
    const Type* own_type = value.type();
    if (!value.is_pending()) return coerce(std::move(value), own_type);
    const source::Span span = value.pending_value().span;
    if (is_nulltype(own_type)) return {nullptr, CoerceError::Build, {BuildErrorKind::NoDefault, span}};
    return coerce(std::move(value), default_literal_type(registry, own_type));
}

} // namespace xenon::semantic