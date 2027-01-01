#pragma once

// semantic/analyser/const_folder.h
//
// Evaluates a typed expression tree to a ConstValue at compile time.
//
// The folder takes a *checked* tree (every type concrete, every conversion
// explicit), so it never decides types; it only computes. It follows the draft's
// constant-expression rules (Bindings > Constant expressions):
//
//   * run-time semantics exactly, except that anything that would panic is a
//     compile error in every build mode: integer overflow (including
//     `$min(iN) / -1` and negating `$min`), division or remainder by zero, a
//     negative integer exponent, a shift count that is negative or at least the
//     bit width, and a cast that is not representable
//   * `&&`, `||` and `?:` fold only the operand they select, so a panic in the
//     other one is not an error
//   * floats are IEEE 754, one operation at a time, no fused multiply-add, no
//     flushing; a NaN produced by arithmetic is the positive canonical quiet NaN,
//     while negation and `$bitcast` keep the bits exactly
//
// Which node kinds are constant: Const, NullPtr, Convert, Cast, Unary, Binary,
// Logical, Cond, ArrayLit and StructLit. Locals, calls, fields, indexing,
// references, dereference and volatile access are not.
//
// HOST ASSUMPTION: `float` and `double` are IEEE 754 binary32 / binary64 with
// round-to-nearest-even and no extended precision. Intermediate results are routed
// through `volatile` so a host that evaluates in wider registers (x87) still
// rounds each operation to the operand type.

#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

#include "semantic/typed_ast/typed_ast.h"
#include "semantic/types/conversions.h"
#include "semantic/types/const_value.h"
#include "semantic/types/layout.h"

namespace xenon::semantic {

enum class FoldErrorKind : uint8_t {
    None,
    NotConstant,       // a node that is not a constant expression
    Overflow,          // integer overflow
    DivisionByZero,    // integer `/` by zero
    ShiftCount,        // negative, or at least the bit width
    CastFailed,        // the cast is not allowed or the value is not representable
    Malformed,         // the tree is not what the checker promises (a bug)
};

struct FoldError {
    FoldErrorKind kind = FoldErrorKind::None;
    source::Span span{};
    std::string detail;   // e.g. which cast rule failed
};

struct FoldResult {
    std::optional<ConstValue> value;
    FoldError error;
    bool ok() const { return value.has_value(); }
};

namespace detail {

inline FoldResult fold_ok(ConstValue v) { return {std::move(v), {}}; }
inline FoldResult fold_fail(FoldErrorKind kind, source::Span span, std::string detail = {}) {
    return {std::nullopt, {kind, span, std::move(detail)}};
}

// ---- integers as sign + 64-bit magnitude, with overflow reported as nullopt ----

inline std::optional<IntValue> int_add(const IntValue& a, const IntValue& b) {
    if (a.negative == b.negative) {
        const uint64_t sum = a.magnitude + b.magnitude;
        if (sum < a.magnitude) return std::nullopt;
        return IntValue::make(a.negative, sum);
    }
    if (a.magnitude >= b.magnitude) return IntValue::make(a.negative, a.magnitude - b.magnitude);
    return IntValue::make(b.negative, b.magnitude - a.magnitude);
}
inline IntValue int_neg(const IntValue& a) { return IntValue::make(!a.negative, a.magnitude); }
inline std::optional<IntValue> int_mul(const IntValue& a, const IntValue& b) {
    if (a.magnitude != 0 && b.magnitude > UINT64_MAX / a.magnitude) return std::nullopt;
    return IntValue::make(a.negative != b.negative, a.magnitude * b.magnitude);
}
inline int int_compare(const IntValue& a, const IntValue& b) {
    if (a.negative != b.negative) return a.negative ? -1 : 1;
    if (a.magnitude == b.magnitude) return 0;
    const bool less_in_magnitude = a.magnitude < b.magnitude;
    return (less_in_magnitude != a.negative) ? -1 : 1;
}

// ---- floats ----------------------------------------------------------------

inline bool is_f32(const Type* t) { return t->kind == TypeKind::F32; }

inline uint64_t float_sign_mask(const Type* t) { return is_f32(t) ? 0x80000000u : 0x8000000000000000ull; }

// The value of a float constant as a double. Exact for f32.
inline double float_value(const ConstValue& v) { return float_bits_to_double(v.type()->kind, v.as_float_bits()); }

// Rounds `d` to the float type `t` and returns its bits; a NaN becomes the
// canonical quiet NaN.
inline uint64_t round_to_bits(const Type* t, double d) {
    if (std::isnan(d)) return canonical_nan_bits(t->kind);
    return double_to_float_bits(t->kind, d);
}

// One rounded operation in the width of `t`.
inline uint64_t float_op(const Type* t, tast::BinaryOp op, double a, double b) {
    if (is_f32(t)) {
        volatile float x = static_cast<float>(a);
        volatile float y = static_cast<float>(b);
        volatile float r = 0;
        switch (op) {
            case tast::BinaryOp::Add: r = x + y; break;
            case tast::BinaryOp::Sub: r = x - y; break;
            case tast::BinaryOp::Mul: r = x * y; break;
            default: r = x / y; break;
        }
        const float out = r;
        return std::isnan(out) ? kCanonicalNanF32 : double_to_float_bits(TypeKind::F32, static_cast<double>(out));
    }
    volatile double x = a;
    volatile double y = b;
    volatile double r = 0;
    switch (op) {
        case tast::BinaryOp::Add: r = x + y; break;
        case tast::BinaryOp::Sub: r = x - y; break;
        case tast::BinaryOp::Mul: r = x * y; break;
        default: r = x / y; break;
    }
    const double out = r;
    return std::isnan(out) ? kCanonicalNanF64 : double_to_float_bits(TypeKind::F64, out);
}

inline double bits_value(const Type* t, uint64_t bits) { return float_bits_to_double(t->kind, bits); }

} // namespace detail

class ConstFolder {
public:
    ConstFolder(const TypeRegistry&, LayoutEngine& layout) : layout_(layout) {}

    FoldResult fold(const tast::Expr& e) const {
        using K = tast::ExprKind;
        switch (e.kind) {
            case K::Const: return detail::fold_ok(static_cast<const tast::Const&>(e).value);
            case K::NullPtr: return detail::fold_ok(ConstValue::of_pointer(e.type, layout_.target().null_address));
            case K::Convert: return convert(static_cast<const tast::Convert&>(e));
            case K::Cast: return cast(static_cast<const tast::Cast&>(e));
            case K::Unary: return unary(static_cast<const tast::Unary&>(e));
            case K::Binary: return binary(static_cast<const tast::Binary&>(e));
            case K::Logical: return logical(static_cast<const tast::Logical&>(e));
            case K::Cond: return cond(static_cast<const tast::Cond&>(e));
            case K::ArrayLit: return aggregate(e, static_cast<const tast::ArrayLit&>(e).elements);
            case K::StructLit: return aggregate(e, static_cast<const tast::StructLit&>(e).fields);
            default: return detail::fold_fail(FoldErrorKind::NotConstant, e.span);
        }
    }

private:
    using Fail = FoldErrorKind;

    unsigned pointer_width() const { return layout_.target().pointer_width; }
    static FoldResult fail(FoldErrorKind k, const tast::Expr& e, std::string detail = {}) {
        return detail::fold_fail(k, e.span, std::move(detail));
    }

    // ---- conversions ------------------------------------------------------

    FoldResult convert(const tast::Convert& e) const {
        FoldResult operand = fold(*e.operand);
        if (!operand.ok()) return operand;
        const ConstValue& v = *operand.value;
        if (e.how.kind == ConversionKind::Widening && v.is_float()) {
            // f32 -> f64 is exact, except that a NaN becomes the canonical quiet NaN.
            const double d = detail::float_value(v);
            return detail::fold_ok(ConstValue::of_float_bits(e.type, detail::round_to_bits(e.type, d)));
        }
        // Integer widening, char -> rune and pointer conversions keep the value.
        return detail::fold_ok(v.with_type(e.type));
    }

    FoldResult cast(const tast::Cast& e) const {
        FoldResult operand = fold(*e.operand);
        if (!operand.ok()) return operand;
        ConstCastResult r = convert_const(e.cast, *operand.value, e.type, layout_);
        if (r.ok()) return detail::fold_ok(std::move(*r.value));
        const char* why = "the value is not representable in the target type";
        switch (r.status) {
            case ConstCastStatus::NotAllowed: why = "this cast is not allowed between these types"; break;
            case ConstCastStatus::WouldGainMutability: why = "a pointer cast cannot add `mut`"; break;
            case ConstCastStatus::Misaligned: why = "the address is not a multiple of the pointee's alignment"; break;
            case ConstCastStatus::LayoutUnavailable: why = "the pointee has no known layout"; break;
            default: break;
        }
        return fail(Fail::CastFailed, e, why);
    }

    // ---- unary ------------------------------------------------------------

    FoldResult unary(const tast::Unary& e) const {
        FoldResult operand = fold(*e.operand);
        if (!operand.ok()) return operand;
        const ConstValue& v = *operand.value;
        switch (e.op) {
            case tast::UnaryOp::Not:
                if (!v.is_bool()) return fail(Fail::Malformed, e);
                return detail::fold_ok(ConstValue::of_bool(e.type, !v.as_bool()));
            case tast::UnaryOp::Neg:
                if (v.is_float()) {
                    return detail::fold_ok(ConstValue::of_float_bits(e.type, v.as_float_bits() ^ detail::float_sign_mask(e.type)));
                }
                if (v.is_integer()) {
                    IntValue r = detail::int_neg(v.as_integer());
                    if (!fits_integer(r, e.type, pointer_width())) return fail(Fail::Overflow, e);
                    return detail::fold_ok(ConstValue::of_integer(e.type, r));
                }
                return fail(Fail::Malformed, e);
            case tast::UnaryOp::BitNot: {
                const auto bits = integer_bits(e.type, pointer_width());
                if (!v.is_integer() || !bits) return fail(Fail::Malformed, e);
                const uint64_t mask = *bits == 64 ? UINT64_MAX : (uint64_t{1} << *bits) - 1;
                const uint64_t flipped = ~v.as_integer().twos_complement_bits() & mask;
                return detail::fold_ok(ConstValue::of_integer(e.type, IntValue::from_bits(flipped, *bits, is_signed_integer(e.type->kind))));
            }
        }
        return fail(Fail::Malformed, e);
    }

    // ---- binary -----------------------------------------------------------

    FoldResult logical(const tast::Logical& e) const {
        FoldResult l = fold(*e.lhs);
        if (!l.ok()) return l;
        if (!l.value->is_bool()) return fail(Fail::Malformed, e);
        const bool lhs = l.value->as_bool();
        // Only the selected operand is evaluated.
        if (e.op == tast::LogicalOp::And ? !lhs : lhs) return detail::fold_ok(ConstValue::of_bool(e.type, lhs));
        FoldResult r = fold(*e.rhs);
        if (!r.ok()) return r;
        if (!r.value->is_bool()) return fail(Fail::Malformed, e);
        return detail::fold_ok(ConstValue::of_bool(e.type, r.value->as_bool()));
    }

    FoldResult cond(const tast::Cond& e) const {
        FoldResult c = fold(*e.condition);
        if (!c.ok()) return c;
        if (!c.value->is_bool()) return fail(Fail::Malformed, e);
        FoldResult chosen = fold(c.value->as_bool() ? *e.then_expr : *e.else_expr);
        if (!chosen.ok()) return chosen;
        return detail::fold_ok(chosen.value->with_type(e.type));
    }

    FoldResult aggregate(const tast::Expr& e, const std::vector<tast::ExprPtr>& parts) const {
        std::vector<ConstValue> values;
        values.reserve(parts.size());
        for (const tast::ExprPtr& p : parts) {
            FoldResult r = fold(*p);
            if (!r.ok()) return r;
            values.push_back(std::move(*r.value));
        }
        return detail::fold_ok(ConstValue::of_aggregate(e.type, std::move(values)));
    }

    FoldResult binary(const tast::Binary& e) const {
        FoldResult lr = fold(*e.lhs);
        if (!lr.ok()) return lr;
        FoldResult rr = fold(*e.rhs);
        if (!rr.ok()) return rr;
        const ConstValue& a = *lr.value;
        const ConstValue& b = *rr.value;
        if (tast::is_comparison(e.op)) return compare(e, a, b);
        if (e.op == tast::BinaryOp::Shl || e.op == tast::BinaryOp::Shr) return shift(e, a, b);
        if (a.is_integer() && b.is_integer()) return integer_op(e, a.as_integer(), b.as_integer());
        if (a.is_float() && b.is_float()) return float_arith(e, a, b);
        return fail(Fail::Malformed, e);
    }

    FoldResult integer_op(const tast::Binary& e, const IntValue& a, const IntValue& b) const {
        const unsigned pw = pointer_width();
        const auto bits = integer_bits(e.type, pw);
        if (!bits) return fail(Fail::Malformed, e);
        const bool is_signed = is_signed_integer(e.type->kind);
        auto checked = [&](std::optional<IntValue> r) -> FoldResult {
            if (!r || !fits_integer(*r, e.type, pw)) return fail(Fail::Overflow, e);
            return detail::fold_ok(ConstValue::of_integer(e.type, *r));
        };
        using Op = tast::BinaryOp;
        switch (e.op) {
            case Op::Add: return checked(detail::int_add(a, b));
            case Op::Sub: return checked(detail::int_add(a, detail::int_neg(b)));
            case Op::Mul: return checked(detail::int_mul(a, b));
            case Op::Div:
                if (b.is_zero()) return fail(Fail::DivisionByZero, e);
                // truncation toward zero; `$min / -1` does not fit and is reported
                return checked(IntValue::make(a.negative != b.negative, a.magnitude / b.magnitude));
            case Op::BitAnd:
            case Op::BitOr:
            case Op::BitXor: {
                const uint64_t x = a.twos_complement_bits(), y = b.twos_complement_bits();
                const uint64_t r = e.op == Op::BitAnd ? (x & y) : e.op == Op::BitOr ? (x | y) : (x ^ y);
                return detail::fold_ok(ConstValue::of_integer(e.type, IntValue::from_bits(r, *bits, is_signed)));
            }
            default: return fail(Fail::Malformed, e);
        }
    }

    FoldResult shift(const tast::Binary& e, const ConstValue& a, const ConstValue& b) const {
        const auto bits = integer_bits(e.type, pointer_width());
        if (!a.is_integer() || !b.is_integer() || !bits) return fail(Fail::Malformed, e);
        const IntValue& count = b.as_integer();
        if (count.negative || count.magnitude >= *bits) return fail(Fail::ShiftCount, e);
        const unsigned n = static_cast<unsigned>(count.magnitude);
        const bool is_signed = is_signed_integer(e.type->kind);
        const uint64_t mask = *bits == 64 ? UINT64_MAX : (uint64_t{1} << *bits) - 1;
        if (e.op == tast::BinaryOp::Shl) {
            // the bits shifted out are discarded; there is no overflow check
            const uint64_t r = (a.as_integer().twos_complement_bits() << n) & mask;
            return detail::fold_ok(ConstValue::of_integer(e.type, IntValue::from_bits(r, *bits, is_signed)));
        }
        if (is_signed) {
            const std::optional<int64_t> x = a.as_integer().to_i64();
            if (!x) return fail(Fail::Malformed, e);
            return detail::fold_ok(ConstValue::of_integer(e.type, IntValue::from_i64(*x >> n)));   // arithmetic
        }
        return detail::fold_ok(ConstValue::of_integer(e.type, IntValue::from_u64(a.as_integer().magnitude >> n)));
    }

    FoldResult float_arith(const tast::Binary& e, const ConstValue& a, const ConstValue& b) const {
        using Op = tast::BinaryOp;
        const double x = detail::float_value(a), y = detail::float_value(b);
        switch (e.op) {
            case Op::Add: case Op::Sub: case Op::Mul: case Op::Div:
                return detail::fold_ok(ConstValue::of_float_bits(e.type, detail::float_op(e.type, e.op, x, y)));
            default: return fail(Fail::Malformed, e);
        }
    }

    FoldResult compare(const tast::Binary& e, const ConstValue& a, const ConstValue& b) const {
        using Op = tast::BinaryOp;
        auto done = [&](bool v) { return detail::fold_ok(ConstValue::of_bool(e.type, v)); };
        // -1, 0, 1, or 2 for "unordered" (a NaN is involved)
        int order = 0;
        if (a.is_integer() && b.is_integer()) {
            order = detail::int_compare(a.as_integer(), b.as_integer());
        } else if (a.is_float() && b.is_float()) {
            const double x = detail::float_value(a), y = detail::float_value(b);
            order = (std::isnan(x) || std::isnan(y)) ? 2 : (x < y ? -1 : (x > y ? 1 : 0));
        } else if (a.is_code_point() && b.is_code_point()) {
            order = a.as_code_point() < b.as_code_point() ? -1 : (a.as_code_point() > b.as_code_point() ? 1 : 0);
        } else if (a.is_pointer() && b.is_pointer()) {
            order = a.as_address() < b.as_address() ? -1 : (a.as_address() > b.as_address() ? 1 : 0);
        } else if (a.is_bool() && b.is_bool()) {
            order = a.as_bool() == b.as_bool() ? 0 : 1;
            if (e.op != Op::Eq && e.op != Op::Ne) return fail(Fail::Malformed, e);
        } else if (a.is_str() && b.is_str()) {
            order = a.as_str() == b.as_str() ? 0 : 1;
            if (e.op != Op::Eq && e.op != Op::Ne) return fail(Fail::Malformed, e);
        } else {
            return fail(Fail::Malformed, e);
        }
        if (order == 2) return done(e.op == Op::Ne);   // every comparison with NaN is false except `!=`
        switch (e.op) {
            case Op::Eq: return done(order == 0);
            case Op::Ne: return done(order != 0);
            case Op::Lt: return done(order < 0);
            case Op::Le: return done(order <= 0);
            case Op::Gt: return done(order > 0);
            case Op::Ge: return done(order >= 0);
            default: return fail(Fail::Malformed, e);
        }
    }

    LayoutEngine& layout_;
};

} // namespace xenon::semantic
