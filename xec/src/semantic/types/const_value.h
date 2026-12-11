#pragma once

// semantic/types/const_value.h
//
// The values of constant expressions, and the value half of the type rules:
// whether a number is representable in a type, and what the four explicit
// conversion intrinsics produce when their operand is constant.
//
// What lives here: the representation (ConstValue), representability checks
// (integer range, integer-to-float exactness, char and rune ranges), and
// convert_const for $cast / $saturate / $truncate / $bitcast.
// What does not: operators, ternaries, name lookup and the evaluator itself.
// Those are the analyser's constant evaluator, which builds on this.
//
// Everything follows run-time semantics, except that anything that would panic at
// run time is reported (NotRepresentable, Misaligned) rather than performed, in
// every build mode.
//
// Floats are stored as their IEEE 754 bit patterns, so a signalling NaN that
// arrives through `$bitcast` survives untouched. A NaN produced by a conversion
// is the positive canonical quiet NaN.

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "semantic/types/conversions.h"
#include "semantic/types/layout.h"
#include "semantic/types/types.h"

namespace xenon::semantic {

// ---------------------------------------------------------------------------
// Integers
// ---------------------------------------------------------------------------

// A mathematical integer wide enough for every Xenon integer type: sign and a
// 64-bit magnitude (so -2^63 and 2^64-1 both fit). Zero is never negative.
struct IntValue {
    bool negative = false;
    uint64_t magnitude = 0;

    static IntValue make(bool neg, uint64_t mag) { return IntValue{neg && mag != 0, mag}; }
    static IntValue from_u64(uint64_t v) { return IntValue{false, v}; }
    static IntValue from_i64(int64_t v) {
        return v < 0 ? IntValue{true, uint64_t{0} - static_cast<uint64_t>(v)}
                     : IntValue{false, static_cast<uint64_t>(v)};
    }
    // The integer whose two's-complement pattern in `width` bits is `bits`,
    // read as signed or unsigned.
    static IntValue from_bits(uint64_t bits, unsigned width, bool is_signed) {
        const uint64_t mask = width == 64 ? UINT64_MAX : (uint64_t{1} << width) - 1;
        bits &= mask;
        if (is_signed && (bits >> (width - 1)) & 1) return IntValue{true, (uint64_t{0} - bits) & mask};
        return IntValue{false, bits};
    }

    bool is_zero() const { return magnitude == 0; }
    IntValue negated() const { return make(!negative, magnitude); }
    std::optional<uint64_t> to_u64() const {
        return negative ? std::nullopt : std::optional<uint64_t>(magnitude);
    }
    std::optional<int64_t> to_i64() const {
        if (!negative) {
            return magnitude <= static_cast<uint64_t>(INT64_MAX) ? std::optional<int64_t>(static_cast<int64_t>(magnitude))
                                                                 : std::nullopt;
        }
        return magnitude <= (uint64_t{1} << 63) ? std::optional<int64_t>(static_cast<int64_t>(uint64_t{0} - magnitude))
                                                : std::nullopt;
    }
    // The value modulo 2^64 as a two's-complement pattern (sign-extended).
    uint64_t twos_complement_bits() const { return negative ? uint64_t{0} - magnitude : magnitude; }

    friend bool operator==(const IntValue&, const IntValue&) = default;
};

// Is `v` within the range of integer type `t` ($min(t) .. $max(t))?
inline bool fits_integer(const IntValue& v, const Type* t, unsigned pointer_width) {
    auto lo = integer_min(t, pointer_width);
    auto hi = integer_max(t, pointer_width);
    if (!lo || !hi) return false;
    if (!v.negative) return v.magnitude <= *hi;
    return v.magnitude <= uint64_t{0} - static_cast<uint64_t>(*lo);   // |$min|
}

// `char` holds 0..127; `rune` holds a Unicode scalar value.
inline bool is_char_value(uint32_t cp) { return cp <= 0x7F; }
inline bool is_unicode_scalar(uint32_t cp) { return cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF); }

// ---------------------------------------------------------------------------
// Floats
// ---------------------------------------------------------------------------

// Bit patterns: the low 32 bits for f32, all 64 for f64.
inline constexpr uint64_t kCanonicalNanF32 = 0x7FC00000u;
inline constexpr uint64_t kCanonicalNanF64 = 0x7FF8000000000000ull;

inline uint64_t canonical_nan_bits(TypeKind k) { return k == TypeKind::F32 ? kCanonicalNanF32 : kCanonicalNanF64; }

inline double float_bits_to_double(TypeKind k, uint64_t bits) {
    if (k == TypeKind::F32) {
        const uint32_t b = static_cast<uint32_t>(bits);
        float f;
        std::memcpy(&f, &b, sizeof f);
        return static_cast<double>(f);
    }
    double d;
    std::memcpy(&d, &bits, sizeof d);
    return d;
}
// f32: rounds `d` to the nearest float first.
inline uint64_t double_to_float_bits(TypeKind k, double d) {
    if (k == TypeKind::F32) {
        const float f = static_cast<float>(d);
        uint32_t b;
        std::memcpy(&b, &f, sizeof b);
        return b;
    }
    uint64_t b;
    std::memcpy(&b, &d, sizeof b);
    return b;
}
inline bool float_bits_are_nan(TypeKind k, uint64_t bits) {
    return k == TypeKind::F32 ? ((bits & 0x7F800000u) == 0x7F800000u && (bits & 0x007FFFFFu) != 0)
                              : ((bits & 0x7FF0000000000000ull) == 0x7FF0000000000000ull &&
                                 (bits & 0x000FFFFFFFFFFFFFull) != 0);
}

// ---------------------------------------------------------------------------
// ConstValue
// ---------------------------------------------------------------------------

struct FloatBits { uint64_t bits = 0; friend bool operator==(const FloatBits&, const FloatBits&) = default; };
struct CodePoint { uint32_t value = 0; friend bool operator==(const CodePoint&, const CodePoint&) = default; };
struct Address { uint64_t value = 0; friend bool operator==(const Address&, const Address&) = default; };

// A value together with its (concrete) type. Array and struct values hold their
// elements / fields in order.
class ConstValue {
public:
    using Payload = std::variant<bool, IntValue, FloatBits, CodePoint, std::string,
                                 std::vector<ConstValue>, Address>;

    static ConstValue of_bool(const Type* t, bool v) { return ConstValue(t, v); }
    static ConstValue of_integer(const Type* t, IntValue v) { return ConstValue(t, v); }
    static ConstValue of_float_bits(const Type* t, uint64_t bits) { return ConstValue(t, FloatBits{bits}); }
    static ConstValue of_code_point(const Type* t, uint32_t cp) { return ConstValue(t, CodePoint{cp}); }
    static ConstValue of_str(const Type* t, std::string bytes) { return ConstValue(t, std::move(bytes)); }
    static ConstValue of_aggregate(const Type* t, std::vector<ConstValue> elements) {
        return ConstValue(t, std::move(elements));
    }
    static ConstValue of_pointer(const Type* t, uint64_t address) { return ConstValue(t, Address{address}); }

    const Type* type() const { return type_; }
    const Payload& payload() const { return payload_; }

    bool is_bool() const { return std::holds_alternative<bool>(payload_); }
    bool is_integer() const { return std::holds_alternative<IntValue>(payload_); }
    bool is_float() const { return std::holds_alternative<FloatBits>(payload_); }
    bool is_code_point() const { return std::holds_alternative<CodePoint>(payload_); }
    bool is_str() const { return std::holds_alternative<std::string>(payload_); }
    bool is_aggregate() const { return std::holds_alternative<std::vector<ConstValue>>(payload_); }
    bool is_pointer() const { return std::holds_alternative<Address>(payload_); }

    bool as_bool() const { return std::get<bool>(payload_); }
    const IntValue& as_integer() const { return std::get<IntValue>(payload_); }
    uint64_t as_float_bits() const { return std::get<FloatBits>(payload_).bits; }
    uint32_t as_code_point() const { return std::get<CodePoint>(payload_).value; }
    const std::string& as_str() const { return std::get<std::string>(payload_); }
    const std::vector<ConstValue>& as_aggregate() const { return std::get<std::vector<ConstValue>>(payload_); }
    uint64_t as_address() const { return std::get<Address>(payload_).value; }

    // The same value retyped (used by identity conversions).
    ConstValue with_type(const Type* t) const { ConstValue c = *this; c.type_ = t; return c; }

    friend bool operator==(const ConstValue&, const ConstValue&) = default;

private:
    template <class T>
    ConstValue(const Type* t, T&& v) : type_(t), payload_(std::forward<T>(v)) {}

    const Type* type_ = nullptr;
    Payload payload_;
};

// ---------------------------------------------------------------------------
// Explicit conversions of constants
// ---------------------------------------------------------------------------

enum class ConstCastStatus : uint8_t {
    Ok,
    NotAllowed,           // the type pair is not accepted (see check_cast)
    WouldGainMutability,  // pointer cast to `*mut` from a non-mutable pointer
    NotRepresentable,     // would panic at run time: a compile error for constants
    Misaligned,           // pointer cast whose address is not a multiple of the pointee's alignment
    LayoutUnavailable,    // the pointee has no layout, so alignment is unknown
};

struct ConstCastResult {
    ConstCastStatus status = ConstCastStatus::NotAllowed;
    std::optional<ConstValue> value;
    bool ok() const { return status == ConstCastStatus::Ok; }
};

namespace detail {

inline ConstCastResult cast_ok(ConstValue v) { return {ConstCastStatus::Ok, std::move(v)}; }
inline ConstCastResult cast_fail(ConstCastStatus s) { return {s, std::nullopt}; }

// Round-to-nearest-even of a 64-bit magnitude to `precision` significant bits,
// returned as a double (exact for precision <= 53).
inline double round_magnitude(uint64_t m, unsigned precision) {
    const unsigned width = static_cast<unsigned>(std::bit_width(m));
    if (width <= precision) return static_cast<double>(m);
    const unsigned shift = width - precision;
    uint64_t q = m >> shift;
    const uint64_t rem = m & ((uint64_t{1} << shift) - 1);
    const uint64_t half = uint64_t{1} << (shift - 1);
    if (rem > half || (rem == half && (q & 1))) ++q;
    return std::ldexp(static_cast<double>(q), static_cast<int>(shift));
}

// Does the integer have an exact representation in the float type?
inline bool int_exact_in_float(const IntValue& v, TypeKind float_kind) {
    if (v.magnitude == 0) return true;
    const unsigned precision = float_kind == TypeKind::F32 ? 24 : 53;
    const unsigned span = static_cast<unsigned>(std::bit_width(v.magnitude)) -
                          static_cast<unsigned>(std::countr_zero(v.magnitude));
    return span <= precision;
}

inline uint64_t int_to_float_bits(TypeKind float_kind, const IntValue& v) {
    double d = round_magnitude(v.magnitude, float_kind == TypeKind::F32 ? 24 : 53);
    if (v.negative) d = -d;
    return double_to_float_bits(float_kind, d);
}

// |d| >= 2^64 does not fit any integer type's magnitude.
inline bool float_to_int_value(double d, IntValue& out) {
    const double t = std::trunc(d);
    if (std::fabs(t) >= 18446744073709551616.0) return false;
    out = IntValue::make(t < 0, static_cast<uint64_t>(std::fabs(t)));
    return true;
}

inline IntValue clamp_integer(const IntValue& v, const Type* t, unsigned pw) {
    if (fits_integer(v, t, pw)) return v;
    return v.negative ? IntValue::from_i64(*integer_min(t, pw)) : IntValue::from_u64(*integer_max(t, pw));
}

// Any integer-like source (integer, bool, char, rune) as an IntValue.
inline std::optional<IntValue> as_int_like(const ConstValue& x) {
    if (x.is_integer()) return x.as_integer();
    if (x.is_bool()) return IntValue::from_u64(x.as_bool() ? 1 : 0);
    if (x.is_code_point()) return IntValue::from_u64(x.as_code_point());
    return std::nullopt;
}

} // namespace detail

// Evaluates `kind(to, x)` for a constant operand. Run-time panics become
// NotRepresentable / Misaligned. The pointer rules need the target's layout (for
// `$alignof` of the pointee); everything else is target independent except the
// width of usize/isize, which comes from `layout.target()`.
inline ConstCastResult convert_const(ExplicitCast kind, const ConstValue& x, const Type* to,
                                     LayoutEngine& layout) {
    using S = ConstCastStatus;
    const Type* from = x.type();
    switch (check_cast(kind, from, to)) {
        case CastVerdict::WouldGainMutability: return detail::cast_fail(S::WouldGainMutability);
        case CastVerdict::Disallowed: return detail::cast_fail(S::NotAllowed);
        case CastVerdict::Allowed: break;
    }
    if (from == to) return detail::cast_ok(x);

    const unsigned pw = layout.target().pointer_width;
    const TypeKind fk = from->kind;
    const TypeKind tk = to->kind;
    const auto number = [&](IntValue v) { return detail::cast_ok(ConstValue::of_integer(to, v)); };
    const auto float_value = [&](uint64_t bits) { return detail::cast_ok(ConstValue::of_float_bits(to, bits)); };

    // ----- $truncate: modulo 2^bits(T) ---------------------------------------
    if (kind == ExplicitCast::Truncate) {
        return number(IntValue::from_bits(x.as_integer().twos_complement_bits(), *integer_bits(to, pw),
                                          is_signed_integer(tk)));
    }

    // ----- $bitcast: the bits, exactly ----------------------------------------
    if (kind == ExplicitCast::Bitcast) {
        uint64_t bits = 0;
        if (x.is_integer()) bits = x.as_integer().twos_complement_bits();
        else if (x.is_float()) bits = x.as_float_bits();
        else if (x.is_bool()) bits = x.as_bool() ? 1 : 0;
        else bits = x.as_code_point();
        const unsigned width = static_cast<unsigned>(*fixed_size_bytes(tk) * 8);
        if (is_float(tk)) return float_value(width == 32 ? (bits & 0xFFFFFFFFu) : bits);
        return number(IntValue::from_bits(bits, width, is_signed_integer(tk)));
    }

    const bool saturate = kind == ExplicitCast::Saturate;

    // ----- pointers ($cast only) ------------------------------------------------
    if (is_ptr(from) || is_ptr(to)) {
        uint64_t address = 0;
        if (is_ptr(from)) address = x.as_address();
        else address = *x.as_integer().to_u64();   // a usize
        if (tk == TypeKind::Usize) return number(IntValue::from_u64(address));
        const PtrType* target = as_ptr(to);
        if (!is_void(target->pointee())) {
            auto align = layout.align_of(target->pointee());
            if (!align) return detail::cast_fail(S::LayoutUnavailable);
            if (address % *align != 0) return detail::cast_fail(S::Misaligned);
        }
        return detail::cast_ok(ConstValue::of_pointer(to, address));
    }

    // ----- floats as the source -------------------------------------------------
    if (is_float(fk)) {
        const uint64_t bits = x.as_float_bits();
        const double d = float_bits_to_double(fk, bits);
        const bool nan = float_bits_are_nan(fk, bits);
        if (is_float(tk)) {
            if (fk == TypeKind::F32) {   // f32 -> f64 is exact
                return float_value(nan ? canonical_nan_bits(tk) : double_to_float_bits(tk, d));
            }
            if (nan) return float_value(canonical_nan_bits(tk));
            const uint64_t out = double_to_float_bits(tk, d);   // f64 -> f32
            const double back = float_bits_to_double(tk, out);
            if (std::isfinite(d) && std::isinf(back)) {
                if (!saturate) return detail::cast_fail(S::NotRepresentable);
                const double max = std::numeric_limits<float>::max();
                return float_value(double_to_float_bits(tk, d < 0 ? -max : max));
            }
            return float_value(out);
        }
        // float -> integer
        if (nan) {
            if (saturate) return number(IntValue{});
            return detail::cast_fail(S::NotRepresentable);
        }
        IntValue v;
        const bool in_range = !std::isinf(d) && detail::float_to_int_value(d, v);
        if (!in_range) {
            if (!saturate) return detail::cast_fail(S::NotRepresentable);
            // Beyond every integer range (or an infinity): clamp to the matching bound.
            return number(detail::clamp_integer(IntValue::make(d < 0, UINT64_MAX), to, pw));
        }
        if (saturate) return number(detail::clamp_integer(v, to, pw));
        return fits_integer(v, to, pw) ? number(v) : detail::cast_fail(S::NotRepresentable);
    }

    // ----- integer-like sources (integer, bool, char, rune) -----------------------
    const IntValue v = *detail::as_int_like(x);
    if (is_integer(tk)) {
        if (fits_integer(v, to, pw)) return number(v);
        if (saturate) return number(detail::clamp_integer(v, to, pw));
        return detail::cast_fail(S::NotRepresentable);
    }
    if (is_float(tk)) return float_value(detail::int_to_float_bits(tk, v));
    // To char or rune: a code point.
    if (v.negative || v.magnitude > 0xFFFFFFFFull) return detail::cast_fail(S::NotRepresentable);
    const uint32_t cp = static_cast<uint32_t>(v.magnitude);
    const bool valid = tk == TypeKind::Char ? is_char_value(cp) : is_unicode_scalar(cp);
    return valid ? detail::cast_ok(ConstValue::of_code_point(to, cp)) : detail::cast_fail(S::NotRepresentable);
}

} // namespace xenon::semantic