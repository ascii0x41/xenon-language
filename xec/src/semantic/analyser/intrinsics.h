#pragma once

// semantic/analyser/intrinsics.h
//
// The intrinsics: names the compiler defines, spelled `$name` with a lower-case
// first letter (constants start upper-case, so the two never collide). This file
// is the one table of what each intrinsic is and the pure rules for typing it:
//
//   * how the parser delivers it (a node of its own, or a call to `$name`),
//   * whether it may appear in a constant expression,
//   * whether it needs `unsafe`,
//   * how it is lowered,
//   * and its typing, as functions that take types and return a type or the
//     reason it is rejected. They emit no diagnostics: the expression checker
//     words the errors, so the wording lives next to the source spans.
//
// It lives in analyser/ and not in types/ because typing, constant evaluation and
// lowering of an intrinsic are not facts about types.
//
// NOT intrinsics: the remainder operations (`mod`, `modulo`) and power are runtime
// functions, not operators or intrinsics. `$ct_if` is a TODO with the grammar.

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "semantic/types/const_value.h"
#include "semantic/types/conversions.h"
#include "semantic/types/layout.h"
#include "semantic/types/type_registry.h"
#include "semantic/typed_ast/typed_ast.h"

namespace xenon::semantic {

enum class Intrinsic : uint8_t {
    Ref, Ptr,                                  // $ref, $ptr
    Cast, Bitcast, Saturate, Truncate,         // $cast, $bitcast, $saturate, $truncate
    Sizeof, Alignof,                           // $sizeof, $alignof
    Min, Max, Tiny, Epsilon,                   // $min, $max, $tiny, $epsilon
    VolatileRead, VolatileWrite,               // $volatile_read, $volatile_write
};

// How the parser hands the intrinsic over.
enum class IntrinsicSyntax : uint8_t {
    Node,   // a node of its own (RefExpr/PtrExpr, CastExpr, SizeofExpr, ...)
    Call,   // a CallExpr whose callee is the `$name` path
};

// Whether it may appear in a constant expression.
enum class ConstUse : uint8_t {
    Always,              // needs only its type argument
    IfOperandsConstant,  // constant when every value operand is
    Never,               // `$ref`, `$ptr`, volatile access
};

// What the code generator does with it.
enum class Lowering : uint8_t {
    Fold,           // always a constant; nothing is left to lower (but see ConstUse)
    Convert,        // a value conversion (tast::Cast)
    AddressOf,      // the address of a place (tast::AddrOf)
    VolatileLoad,   // tast::VolatileRead
    VolatileStore,  // tast::VolatileWrite
};

struct IntrinsicInfo {
    Intrinsic id;
    std::string_view name;       // without the sigil
    IntrinsicSyntax syntax;
    ConstUse constness;
    bool needs_unsafe;           // draft, Memory: volatile access is an unsafe operation
    Lowering lowering;
    // `$ref(...)` may appear only where a reference type is expected (draft,
    // Memory): `r = $ref(y)` and `x + $ref(x)` are errors. The checker enforces it.
    bool needs_reference_context;
    std::string_view shape;      // for messages: how it is written
};

inline constexpr std::array<IntrinsicInfo, 14> kIntrinsics = {{
    {Intrinsic::Ref,           "ref",            IntrinsicSyntax::Node, ConstUse::Never,              false, Lowering::AddressOf,     true,  "$ref(place) or $ref(mut place)"},
    {Intrinsic::Ptr,           "ptr",            IntrinsicSyntax::Node, ConstUse::Never,              false, Lowering::AddressOf,     false, "$ptr(place) or $ptr(mut place)"},
    {Intrinsic::Cast,          "cast",           IntrinsicSyntax::Node, ConstUse::IfOperandsConstant, false, Lowering::Convert,       false, "$cast(T, value)"},
    {Intrinsic::Bitcast,       "bitcast",        IntrinsicSyntax::Node, ConstUse::IfOperandsConstant, false, Lowering::Convert,       false, "$bitcast(T, value)"},
    {Intrinsic::Saturate,      "saturate",       IntrinsicSyntax::Node, ConstUse::IfOperandsConstant, false, Lowering::Convert,       false, "$saturate(T, value)"},
    {Intrinsic::Truncate,      "truncate",       IntrinsicSyntax::Node, ConstUse::IfOperandsConstant, false, Lowering::Convert,       false, "$truncate(T, value)"},
    {Intrinsic::Sizeof,        "sizeof",         IntrinsicSyntax::Node, ConstUse::Always,             false, Lowering::Fold,          false, "$sizeof(T)"},
    {Intrinsic::Alignof,       "alignof",        IntrinsicSyntax::Node, ConstUse::Always,             false, Lowering::Fold,          false, "$alignof(T)"},
    {Intrinsic::Min,           "min",            IntrinsicSyntax::Node, ConstUse::Always,             false, Lowering::Fold,          false, "$min(T)"},
    {Intrinsic::Max,           "max",            IntrinsicSyntax::Node, ConstUse::Always,             false, Lowering::Fold,          false, "$max(T)"},
    {Intrinsic::Tiny,          "tiny",           IntrinsicSyntax::Node, ConstUse::Always,             false, Lowering::Fold,          false, "$tiny(T)"},
    {Intrinsic::Epsilon,       "epsilon",        IntrinsicSyntax::Node, ConstUse::Always,             false, Lowering::Fold,          false, "$epsilon(T)"},
    {Intrinsic::VolatileRead,  "volatile_read",  IntrinsicSyntax::Call, ConstUse::Never,              true,  Lowering::VolatileLoad,  false, "$volatile_read(pointer)"},
    {Intrinsic::VolatileWrite, "volatile_write", IntrinsicSyntax::Call, ConstUse::Never,              true,  Lowering::VolatileStore, false, "$volatile_write(pointer, value)"},
}};

inline const IntrinsicInfo& info_of(Intrinsic id) {
    for (const IntrinsicInfo& i : kIntrinsics) {
        if (i.id == id) return i;
    }
    return kIntrinsics[0];   // unreachable: the table is complete (see the test)
}

// `name` is written without the sigil.
inline const IntrinsicInfo* find_intrinsic(std::string_view name) {
    for (const IntrinsicInfo& i : kIntrinsics) {
        if (i.name == name) return &i;
    }
    return nullptr;
}

// Only the intrinsics delivered as calls can be looked up by a call's callee name.
inline const IntrinsicInfo* find_call_intrinsic(std::string_view name) {
    const IntrinsicInfo* i = find_intrinsic(name);
    return i && i->syntax == IntrinsicSyntax::Call ? i : nullptr;
}

// An intrinsic's name is reserved: a name that starts with a lower-case letter
// after `$` can never be a user constant (constants start upper-case).
inline bool is_intrinsic_name(std::string_view name) { return find_intrinsic(name) != nullptr; }

// ---------------------------------------------------------------------------
// Limits: $min, $max, $tiny, $epsilon
// ---------------------------------------------------------------------------

inline std::optional<Intrinsic> limit_intrinsic(Intrinsic id) {
    switch (id) {
        case Intrinsic::Min: case Intrinsic::Max: case Intrinsic::Tiny: case Intrinsic::Epsilon: return id;
        default: return std::nullopt;
    }
}

// The value of `$min(T)` and friends, or nullopt if the intrinsic is not defined
// for `t`: `$min`/`$max` take any integer or float type, `$tiny`/`$epsilon` only
// floats. `$min(f64)` is `-$max(f64)`, not the smallest positive value.
inline std::optional<ConstValue> limit_value(Intrinsic id, const Type* t, unsigned pointer_width) {
    if (!t) return std::nullopt;
    if (is_integer(t)) {
        if (id == Intrinsic::Min) {
            const std::optional<int64_t> lo = integer_min(t, pointer_width);
            if (!lo) return std::nullopt;
            return ConstValue::of_integer(t, IntValue::from_i64(*lo));
        }
        if (id == Intrinsic::Max) {
            const std::optional<uint64_t> hi = integer_max(t, pointer_width);
            if (!hi) return std::nullopt;
            return ConstValue::of_integer(t, IntValue::from_u64(*hi));
        }
        return std::nullopt;
    }
    if (const auto props = float_properties(t)) {
        double d = 0;
        switch (id) {
            case Intrinsic::Min: d = -props->max; break;
            case Intrinsic::Max: d = props->max; break;
            case Intrinsic::Tiny: d = props->tiny; break;
            case Intrinsic::Epsilon: d = props->epsilon; break;
            default: return std::nullopt;
        }
        return ConstValue::of_float_bits(t, double_to_float_bits(t->kind, d));
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// $sizeof, $alignof
// ---------------------------------------------------------------------------

struct SizeOrAlign {
    std::optional<ConstValue> value;   // a `usize`
    LayoutFailure failure = LayoutFailure::None;
};

inline SizeOrAlign size_or_align_value(Intrinsic id, LayoutEngine& layout, const TypeRegistry& registry, const Type* t) {
    SizeOrAlign out;
    const LayoutResult r = layout.layout_of(t);
    if (!r.ok()) {
        out.failure = r.failure;
        return out;
    }
    const uint64_t v = id == Intrinsic::Sizeof ? r.layout.size : r.layout.align;
    out.value = ConstValue::of_integer(registry.primitive(TypeKind::Usize), IntValue::from_u64(v));
    return out;
}

// ---------------------------------------------------------------------------
// $cast, $bitcast, $saturate, $truncate
// ---------------------------------------------------------------------------

inline std::optional<ExplicitCast> cast_kind_of(Intrinsic id) {
    switch (id) {
        case Intrinsic::Cast: return ExplicitCast::Cast;
        case Intrinsic::Bitcast: return ExplicitCast::Bitcast;
        case Intrinsic::Saturate: return ExplicitCast::Saturate;
        case Intrinsic::Truncate: return ExplicitCast::Truncate;
        default: return std::nullopt;
    }
}

// ---------------------------------------------------------------------------
// $ref, $ptr
// ---------------------------------------------------------------------------

enum class AddressError : uint8_t {
    None,
    NotAPlace,           // `$ref(1)`, `$ref(a + b)`, `$ref("hi")`
    NeedsMutablePlace,   // `$ref(mut x)` / `$ptr(mut x)` on an immutable place
    UnsizedOperand,      // the operand type cannot be pointed at (e.g. `void`)
};

// How the operand is used.
enum class AddressForm : uint8_t {
    OfPlace,      // the address of the operand's own storage
    CopyOfRef,    // `$ref(r)` where `r` is a reference: a copy of `r` (no `&&T`)
    ThroughRef,   // `$ptr(r)` where `r` is a reference: points at the referent
};

struct AddressResult {
    const Type* type = nullptr;
    AddressForm form = AddressForm::OfPlace;
    AddressError error = AddressError::None;
    bool ok() const { return error == AddressError::None; }
};

// Typing of `$ref(operand)`, `$ref(mut operand)`, `$ptr(operand)`, `$ptr(mut ...)`.
//   operand_type / operand_category: of the (already checked) operand
//   is_ref: `$ref` (true) or `$ptr` (false)
//   is_mut: the `mut` marker was written
//
// `$ref(x)` is `&T`, `$ref(mut x)` is `&mut T`, `$ptr(x)` is `*T`, `$ptr(mut x)` is
// `*mut T`; `mut` needs a mutable place. For a reference operand `r: &T`, `$ref(r)`
// is a copy of `r` and `$ptr(r)` points at the referent; `mut` then requires `r` to
// be `&mut T` (the place being borrowed is the referent). An Error operand gives
// an Error result silently.
// TODO(OPEN): `$ref(r)` with `r: &mut T` and no `mut` marker: this gives `&T`, a
// shared view of the referent; the draft does not say.
inline AddressResult address_of(TypeRegistry& registry, bool is_ref, bool is_mut, const Type* operand_type,
                                tast::Category operand_category) {
    AddressResult out;
    if (!operand_type || is_error(operand_type)) {
        out.type = registry.error_type();
        return out;
    }
    if (const RefType* r = as_ref(operand_type)) {
        out.form = is_ref ? AddressForm::CopyOfRef : AddressForm::ThroughRef;
        if (is_mut && !r->is_mut()) {
            out.error = AddressError::NeedsMutablePlace;
            return out;
        }
        out.type = is_ref ? registry.ref(is_mut, r->pointee()) : registry.ptr(is_mut, r->pointee());
        return out;
    }
    if (!tast::is_place(operand_category)) {
        out.error = AddressError::NotAPlace;
        return out;
    }
    if (is_mut && operand_category != tast::Category::MutPlace) {
        out.error = AddressError::NeedsMutablePlace;
        return out;
    }
    out.type = is_ref ? registry.ref(is_mut, operand_type) : registry.ptr(is_mut, operand_type);
    if (is_error(out.type)) out.error = AddressError::UnsizedOperand;
    return out;
}

// ---------------------------------------------------------------------------
// $volatile_read, $volatile_write
// ---------------------------------------------------------------------------

enum class VolatileError : uint8_t {
    None,
    NotAPointer,     // the first operand is not `*T` / `*mut T`
    OpaquePointer,   // `*void`: there is nothing to read or write
    NeedsMutPointer, // `$volatile_write` through `*T` (not `*mut T`)
    NotNumeric,      // `T` must be a primitive numeric type
};

struct VolatileResult {
    const Type* value_type = nullptr;   // T: what is read, or what the value must convert to
    const Type* result_type = nullptr;  // T for a read, `void` for a write
    VolatileError error = VolatileError::None;
    bool ok() const { return error == VolatileError::None; }
};

// `$volatile_read(p)` reads a `T` through `p: *T` or `*mut T`.
// `$volatile_write(p, v)` writes `v: T` through `p: *mut T`; the caller converts
// `v` to `value_type`.
inline VolatileResult volatile_access(TypeRegistry& registry, Intrinsic id, const Type* pointer_type) {
    VolatileResult out;
    if (!pointer_type || is_error(pointer_type)) {
        out.result_type = out.value_type = registry.error_type();
        return out;
    }
    const PtrType* p = as_ptr(pointer_type);
    if (!p) {
        out.error = VolatileError::NotAPointer;
        return out;
    }
    if (is_void(p->pointee())) {
        out.error = VolatileError::OpaquePointer;
        return out;
    }
    if (!is_numeric(p->pointee())) {
        out.error = VolatileError::NotNumeric;
        return out;
    }
    if (id == Intrinsic::VolatileWrite && !p->is_mut()) {
        out.error = VolatileError::NeedsMutPointer;
        return out;
    }
    out.value_type = p->pointee();
    out.result_type = id == Intrinsic::VolatileRead ? p->pointee() : registry.primitive(TypeKind::Void);
    return out;
}

} // namespace xenon::semantic
