#pragma once

// semantic/types/types.h
//
// A Type is an immutable fact about meaning. It is not a symbol: it has no
// name table and no method table, and this header does not include astlib.
// Methods, associated functions and constants live on the Type *symbol*
// (symbols/), which wraps a `const Type*`.
//
// Identity
//   * Equality is pointer equality. TypeRegistry interns every type; nothing
//     here may be compared by display name.
//   * Structural types (Ref, Ptr, Array) are keyed by kind, mutability,
//     component pointers and length. Structs are nominal: the key is the
//     declaration, never the field list.
//   * &T, &mut T, *T and *mut T are four distinct types.
//
// Construction
//   Every constructor is private and befriends TypeRegistry
//   (types/type_registry.h), which is the only place types are created.
//
// Target dependence
//   Nothing here knows the target. Queries whose answer depends on the pointer
//   width (usize/isize bit width and limits) take `pointer_width` explicitly.
//   Sizes and alignments are layout.h's job.

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/source/span.h"

namespace xenon::semantic {

class TypeRegistry;

// ---------------------------------------------------------------------------
// Kinds
// ---------------------------------------------------------------------------

enum class TypeKind : uint8_t {
    // Integers. isize/usize are distinct kinds even when their width equals a
    // fixed-width integer's.
    I8, I16, I32, I64, Isize,
    U8, U16, U32, U64, Usize,
    // IEEE 754 binary32 / binary64.
    F32, F64,
    Bool,      // 1 byte
    Char,      // 1 byte, values 0..127
    Rune,      // 4 bytes, a Unicode scalar value
    Str,       // read-only view: pointer + length
    Void,      // only a function result, or the pointee of a pointer
    NullType,  // the type of `nullptr`

    Ref,       // Ref(mut, T); T is never void
    Ptr,       // Ptr(mut, T); T may be void
    Array,     // Array(N, T); N >= 1, T any sized type
    Struct,    // nominal

    // Internal kinds. None of these may appear in the typed AST.
    Error,         // absorbing: an operation involving it yields Error, silently
    IntLiteral,    // provisional types of unsuffixed literals during checking
    FloatLiteral,
    RuneLiteral,
};

// How a width-dependent query learns the target. 16, 32 or 64.
constexpr bool is_valid_pointer_width(unsigned width) {
    return width == 16 || width == 32 || width == 64;
}

constexpr bool is_signed_integer(TypeKind k) {
    return k == TypeKind::I8 || k == TypeKind::I16 || k == TypeKind::I32 ||
           k == TypeKind::I64 || k == TypeKind::Isize;
}
constexpr bool is_unsigned_integer(TypeKind k) {
    return k == TypeKind::U8 || k == TypeKind::U16 || k == TypeKind::U32 ||
           k == TypeKind::U64 || k == TypeKind::Usize;
}
constexpr bool is_integer(TypeKind k) { return is_signed_integer(k) || is_unsigned_integer(k); }
constexpr bool is_float(TypeKind k) { return k == TypeKind::F32 || k == TypeKind::F64; }
constexpr bool is_numeric(TypeKind k) { return is_integer(k) || is_float(k); }
constexpr bool is_pointer_sized_integer(TypeKind k) { return k == TypeKind::Isize || k == TypeKind::Usize; }
constexpr bool is_literal_kind(TypeKind k) {
    return k == TypeKind::IntLiteral || k == TypeKind::FloatLiteral || k == TypeKind::RuneLiteral;
}

// Width in bits of a fixed-width integer; nullopt for everything else,
// including isize/usize (their width is the target's).
constexpr std::optional<unsigned> fixed_integer_bits(TypeKind k) {
    switch (k) {
        case TypeKind::I8:  case TypeKind::U8:  return 8;
        case TypeKind::I16: case TypeKind::U16: return 16;
        case TypeKind::I32: case TypeKind::U32: return 32;
        case TypeKind::I64: case TypeKind::U64: return 64;
        default: return std::nullopt;
    }
}

// Source spelling of a kind that has one ("i32", "usize", "str", ...). Composite
// and internal kinds return their descriptive form.
constexpr std::string_view kind_name(TypeKind k) {
    switch (k) {
        case TypeKind::I8: return "i8";
        case TypeKind::I16: return "i16";
        case TypeKind::I32: return "i32";
        case TypeKind::I64: return "i64";
        case TypeKind::Isize: return "isize";
        case TypeKind::U8: return "u8";
        case TypeKind::U16: return "u16";
        case TypeKind::U32: return "u32";
        case TypeKind::U64: return "u64";
        case TypeKind::Usize: return "usize";
        case TypeKind::F32: return "f32";
        case TypeKind::F64: return "f64";
        case TypeKind::Bool: return "bool";
        case TypeKind::Char: return "char";
        case TypeKind::Rune: return "rune";
        case TypeKind::Str: return "str";
        case TypeKind::Void: return "void";
        case TypeKind::NullType: return "nulltype";
        case TypeKind::Ref: return "reference";
        case TypeKind::Ptr: return "pointer";
        case TypeKind::Array: return "array";
        case TypeKind::Struct: return "struct";
        case TypeKind::Error: return "<error>";
        case TypeKind::IntLiteral: return "{integer}";
        case TypeKind::FloatLiteral: return "{float}";
        case TypeKind::RuneLiteral: return "{rune}";
    }
    return "<invalid TypeKind>";
}

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------

// Types are lent out as `const Type*` and owned by the TypeRegistry, which must
// outlive every pointer it handed out. Destructors are inaccessible, so a stray
// `delete` on a type does not compile; only TypeDeleter (used by the registry's
// storage) can free one.
class Type {
public:
    const TypeKind kind;

    Type(const Type&) = delete;
    Type& operator=(const Type&) = delete;

protected:
    explicit Type(TypeKind k) : kind(k) {}
    virtual ~Type() = default;
    friend struct TypeDeleter;
};

struct TypeDeleter {
    void operator()(const Type* t) const noexcept { delete t; }
};
using TypeOwner = std::unique_ptr<Type, TypeDeleter>;

// Integers, floats, bool, char, rune, str, void, nulltype, and the internal
// Error and literal kinds: everything with no components.
class PrimitiveType final : public Type {
    friend class TypeRegistry;
    ~PrimitiveType() override = default;
    explicit PrimitiveType(TypeKind k) : Type(k) {
        assert(k != TypeKind::Ref && k != TypeKind::Ptr && k != TypeKind::Array && k != TypeKind::Struct);
    }
};

// &T or &mut T. The pointee is never void (and never itself a reference; that
// is the registry's rule to enforce when interning).
class RefType final : public Type {
    friend class TypeRegistry;
    ~RefType() override = default;
    bool mut_;
    const Type* pointee_;
    RefType(bool is_mut, const Type* pointee) : Type(TypeKind::Ref), mut_(is_mut), pointee_(pointee) {
        assert(pointee && pointee->kind != TypeKind::Void);
    }
public:
    bool is_mut() const { return mut_; }
    const Type* pointee() const { return pointee_; }
};

// *T or *mut T. The pointee may be void.
class PtrType final : public Type {
    friend class TypeRegistry;
    ~PtrType() override = default;
    bool mut_;
    const Type* pointee_;
    PtrType(bool is_mut, const Type* pointee) : Type(TypeKind::Ptr), mut_(is_mut), pointee_(pointee) {
        assert(pointee);
    }
public:
    bool is_mut() const { return mut_; }
    const Type* pointee() const { return pointee_; }
};

// [N]T. N is already evaluated and at least 1.
class ArrayType final : public Type {
    friend class TypeRegistry;
    ~ArrayType() override = default;
    uint64_t length_;
    const Type* element_;
    ArrayType(uint64_t length, const Type* element) : Type(TypeKind::Array), length_(length), element_(element) {
        assert(length >= 1 && element);
    }
public:
    uint64_t length() const { return length_; }
    const Type* element() const { return element_; }
};

// `$[layout(...)]` on a struct. Default layout is unspecified by the language
// (see layout.h).
enum class LayoutAttribute : uint8_t { Default, C };

struct StructField {
    std::string name;
    const Type* type = nullptr;
    bool is_public = false;
    source::Span span{};
};

// A `type %Name { ... }` declaration. Created incomplete (usable behind
// pointers straight away) and completed once, after its field types resolve.
// Methods, associated functions and constants are not here; they are symbols.
class StructType final : public Type {
    friend class TypeRegistry;
    ~StructType() override = default;

    std::string name_;     // simple name, no '%' sigil
    std::string module_;   // module path as written ("a.b"); empty for global scope
    bool complete_ = false;
    LayoutAttribute layout_ = LayoutAttribute::Default;
    std::vector<StructField> fields_;   // declaration order

    StructType(std::string name, std::string module)
        : Type(TypeKind::Struct), name_(std::move(name)), module_(std::move(module)) {}

    // Called once by TypeRegistry::complete_struct after it has checked the
    // fields (including direct self-containment).
    void complete(std::vector<StructField> fields, LayoutAttribute layout) {
        assert(!complete_);
        fields_ = std::move(fields);
        layout_ = layout;
        complete_ = true;
    }

public:
    const std::string& name() const { return name_; }
    const std::string& module() const { return module_; }
    bool is_complete() const { return complete_; }

    // The accessors below require a complete struct.
    LayoutAttribute layout_attribute() const { assert(complete_); return layout_; }
    const std::vector<StructField>& fields() const { assert(complete_); return fields_; }

    std::optional<size_t> field_index(std::string_view field_name) const {
        assert(complete_);
        for (size_t i = 0; i < fields_.size(); ++i) {
            if (fields_[i].name == field_name) return i;
        }
        return std::nullopt;
    }
    const StructField* find_field(std::string_view field_name) const {
        auto index = field_index(field_name);
        return index ? &fields_[*index] : nullptr;
    }
};

// Null-safe checked downcasts: nullptr when `t` is null or of another kind.
inline const RefType* as_ref(const Type* t) {
    return t && t->kind == TypeKind::Ref ? static_cast<const RefType*>(t) : nullptr;
}
inline const PtrType* as_ptr(const Type* t) {
    return t && t->kind == TypeKind::Ptr ? static_cast<const PtrType*>(t) : nullptr;
}
inline const ArrayType* as_array(const Type* t) {
    return t && t->kind == TypeKind::Array ? static_cast<const ArrayType*>(t) : nullptr;
}
inline const StructType* as_struct(const Type* t) {
    return t && t->kind == TypeKind::Struct ? static_cast<const StructType*>(t) : nullptr;
}

// ---------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------

// Kind predicates (null-safe: a null type is none of them).
inline bool is_error(const Type* t) { return t && t->kind == TypeKind::Error; }
inline bool is_void(const Type* t) { return t && t->kind == TypeKind::Void; }
inline bool is_nulltype(const Type* t) { return t && t->kind == TypeKind::NullType; }
inline bool is_ref(const Type* t) { return t && t->kind == TypeKind::Ref; }
inline bool is_ptr(const Type* t) { return t && t->kind == TypeKind::Ptr; }
inline bool is_array(const Type* t) { return t && t->kind == TypeKind::Array; }
inline bool is_struct(const Type* t) { return t && t->kind == TypeKind::Struct; }
inline bool is_signed_integer(const Type* t) { return t && is_signed_integer(t->kind); }
inline bool is_unsigned_integer(const Type* t) { return t && is_unsigned_integer(t->kind); }
inline bool is_integer(const Type* t) { return t && is_integer(t->kind); }
inline bool is_float(const Type* t) { return t && is_float(t->kind); }
inline bool is_numeric(const Type* t) { return t && is_numeric(t->kind); }
inline bool is_literal(const Type* t) { return t && is_literal_kind(t->kind); }
// `*void` or `*mut void`.
inline bool is_opaque_ptr(const Type* t) {
    const PtrType* p = as_ptr(t);
    return p && is_void(p->pointee());
}

// A type that has a size: not void, not nulltype, not an incomplete struct,
// not an internal kind, and (for arrays) with a sized element.
inline bool is_sized(const Type* t) {
    if (!t) return false;
    switch (t->kind) {
        case TypeKind::Void:
        case TypeKind::NullType:
        case TypeKind::Error:
        case TypeKind::IntLiteral:
        case TypeKind::FloatLiteral:
        case TypeKind::RuneLiteral:
            return false;
        case TypeKind::Struct: {
            // Complete, and every field is itself sized: a struct completed
            // while a field's struct was still incomplete is not sized yet.
            const auto* s = static_cast<const StructType*>(t);
            if (!s->is_complete()) return false;
            for (const StructField& f : s->fields()) {
                if (!is_sized(f.type)) return false;
            }
            return true;
        }
        case TypeKind::Array:
            return is_sized(static_cast<const ArrayType*>(t)->element());
        default:
            return true;
    }
}

// Bit width of an integer type. isize/usize report `pointer_width`.
inline std::optional<unsigned> integer_bits(const Type* t, unsigned pointer_width) {
    if (!is_integer(t)) return std::nullopt;
    if (is_pointer_sized_integer(t->kind)) return pointer_width;
    return fixed_integer_bits(t->kind);
}

// Smallest and largest value of an integer type ($min / $max).
inline std::optional<int64_t> integer_min(const Type* t, unsigned pointer_width) {
    auto bits = integer_bits(t, pointer_width);
    if (!bits) return std::nullopt;
    if (is_unsigned_integer(t->kind)) return 0;
    if (*bits == 64) return std::numeric_limits<int64_t>::min();
    return -(int64_t{1} << (*bits - 1));
}
inline std::optional<uint64_t> integer_max(const Type* t, unsigned pointer_width) {
    auto bits = integer_bits(t, pointer_width);
    if (!bits) return std::nullopt;
    if (is_signed_integer(t->kind)) {
        if (*bits == 64) return static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
        return (uint64_t{1} << (*bits - 1)) - 1;
    }
    if (*bits == 64) return std::numeric_limits<uint64_t>::max();
    return (uint64_t{1} << *bits) - 1;
}

// $min / $max / $tiny / $epsilon for f32 and f64. Values are exact in double.
struct FloatProperties {
    double max;       // most positive finite value; $min is -max, not the smallest positive value
    double tiny;      // smallest positive normal value
    double epsilon;   // gap between 1.0 and the next representable value
};
inline std::optional<FloatProperties> float_properties(const Type* t) {
    if (!t) return std::nullopt;
    if (t->kind == TypeKind::F32) {
        using L = std::numeric_limits<float>;
        return FloatProperties{L::max(), L::min(), L::epsilon()};
    }
    if (t->kind == TypeKind::F64) {
        using L = std::numeric_limits<double>;
        return FloatProperties{L::max(), L::min(), L::epsilon()};
    }
    return std::nullopt;
}

// Does `container` hold `needle` by value, directly or through struct fields
// and array elements? Recursion through a Ref or Ptr does not count: they do
// not embed the pointee's bytes. Incomplete structs contribute no fields.
// complete_struct uses this to reject `%Node` in `%Node` and `[N]%Node` in
// `%Node`.
inline bool contains_by_value(const Type* container, const Type* needle) {
    std::vector<const Type*> stack;   // structs on the current path
    auto walk = [&](auto&& self, const Type* t) -> bool {
        if (!t) return false;
        if (t == needle) return true;
        if (const ArrayType* a = as_array(t)) return self(self, a->element());
        if (const StructType* s = as_struct(t)) {
            if (!s->is_complete()) return false;
            for (const Type* seen : stack) {
                if (seen == s) return false;
            }
            stack.push_back(s);
            for (const StructField& f : s->fields()) {
                if (self(self, f.type)) { stack.pop_back(); return true; }
            }
            stack.pop_back();
        }
        return false;
    };
    return walk(walk, container);
}

// User-facing spelling, e.g. `&mut %Particle`, `*void`, `[3]f64`. Structs print
// as `%Name`; with `qualify_structs` they print as `module.%Name`, which the
// caller should request when two types in the message share a name.
inline std::string to_string(const Type* t, bool qualify_structs = false) {
    if (!t) return "<null>";
    switch (t->kind) {
        case TypeKind::Ref: {
            const auto* r = static_cast<const RefType*>(t);
            return std::string(r->is_mut() ? "&mut " : "&") + to_string(r->pointee(), qualify_structs);
        }
        case TypeKind::Ptr: {
            const auto* p = static_cast<const PtrType*>(t);
            return std::string(p->is_mut() ? "*mut " : "*") + to_string(p->pointee(), qualify_structs);
        }
        case TypeKind::Array: {
            const auto* a = static_cast<const ArrayType*>(t);
            return "[" + std::to_string(a->length()) + "]" + to_string(a->element(), qualify_structs);
        }
        case TypeKind::Struct: {
            const auto* s = static_cast<const StructType*>(t);
            if (qualify_structs && !s->module().empty()) return s->module() + ".%" + s->name();
            return "%" + s->name();
        }
        default:
            return std::string(kind_name(t->kind));
    }
}

// ---------------------------------------------------------------------------
// Signatures
// ---------------------------------------------------------------------------

enum class ReceiverForm : uint8_t { None, Value, Ref, RefMut };

// What makes two overloads "the same function": parameter types, receiver form
// and owning type (for members; null for free functions). The return type and
// parameter `mut` are deliberately not part of it, and `self` and `mut self`
// are one receiver form. Two functions with an equal name and an equal
// Signature in one overload set are a redeclaration error.
struct Signature {
    std::vector<const Type*> parameters;   // excludes the receiver
    ReceiverForm receiver = ReceiverForm::None;
    const Type* owner = nullptr;

    bool operator==(const Signature& other) const noexcept {
        return parameters == other.parameters && receiver == other.receiver && owner == other.owner;
    }
};

} // namespace xenon::semantic