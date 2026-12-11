#pragma once

// semantic/types/type_registry.h
//
// The TypeRegistry owns every Type and interns them, so type identity is
// pointer equality. It lends out `const Type*` (structs are lent as mutable
// `StructType*` only so they can be completed).
//
// Lifetime
//   * Every pointer the registry returns is valid until the registry is
//     destroyed. Types cannot be deleted by callers (inaccessible destructors).
//   * The registry is neither copyable nor movable, so pointers can never end up
//     attached to the wrong registry or to a moved-from one.
//   * Never mix types from two registries.
//
// The registry reports nothing. Where an operand is invalid, the builders return
// the Error type, and the `*_problem` functions say why, so the analyser can
// decide whether and how to report. An Error operand is absorbing: it yields
// Error with problem ErrorOperand, which should not be reported again.

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "semantic/types/types.h"

namespace xenon::semantic {

// Why a Ref, Ptr or Array could not be formed.
enum class TypeProblem {
    None,
    ErrorOperand,     // operand is already Error: absorb silently
    InvalidOperand,   // null, nulltype or a provisional literal type as an operand
    VoidPointee,      // &void (`*void` is fine)
    RefToRef,         // &&T
    ZeroLength,       // [0]T
    VoidElement,      // [N]void
};

// Why a struct's field list needed repair at completion.
enum class StructProblem {
    DuplicateField,    // two fields share a name
    InvalidFieldType,  // void, nulltype or a provisional literal type
    SelfContaining,    // the struct contains itself by value (directly or via arrays/structs)
    EmptyCLayout,      // `$[layout("C")]` on a struct with no fields
};

struct StructIssue {
    StructProblem problem;
    size_t field_index;   // index of the offending field; 0 for EmptyCLayout
};

class TypeRegistry {
public:
    TypeRegistry() {
        for (size_t i = 0; i < kKindCount; ++i) {
            const auto kind = static_cast<TypeKind>(i);
            if (is_composite(kind)) continue;
            primitives_[i] = adopt(new PrimitiveType(kind));
        }
    }
    TypeRegistry(const TypeRegistry&) = delete;
    TypeRegistry& operator=(const TypeRegistry&) = delete;
    TypeRegistry(TypeRegistry&&) = delete;
    TypeRegistry& operator=(TypeRegistry&&) = delete;
    ~TypeRegistry() = default;

    // --- Primitives and internal kinds -------------------------------------

    // Any non-composite kind: integers, floats, bool, char, rune, str, void,
    // nulltype, Error and the three literal kinds.
    const Type* primitive(TypeKind kind) const {
        assert(!is_composite(kind));
        return primitives_[static_cast<size_t>(kind)];
    }
    const Type* void_type() const { return primitive(TypeKind::Void); }
    const Type* null_type() const { return primitive(TypeKind::NullType); }
    const Type* error_type() const { return primitive(TypeKind::Error); }
    const Type* int_literal() const { return primitive(TypeKind::IntLiteral); }
    const Type* float_literal() const { return primitive(TypeKind::FloatLiteral); }
    const Type* rune_literal() const { return primitive(TypeKind::RuneLiteral); }

    // Source spelling of a built-in type ("i32", "usize", "str", "void", ...) to
    // its type, or nullptr. `nulltype`, Error and the literal kinds have no
    // spelling in source.
    const Type* find_primitive(std::string_view spelling) const {
        for (size_t i = 0; i < kKindCount; ++i) {
            const auto kind = static_cast<TypeKind>(i);
            if (is_composite(kind) || kind == TypeKind::NullType || kind == TypeKind::Error ||
                is_literal_kind(kind)) {
                continue;
            }
            if (kind_name(kind) == spelling) return primitives_[i];
        }
        return nullptr;
    }

    // --- Structural types ---------------------------------------------------

    // Validity of the operands, without building anything.
    static TypeProblem ref_problem(const Type* pointee) {
        if (!pointee) return TypeProblem::InvalidOperand;
        switch (pointee->kind) {
            case TypeKind::Error: return TypeProblem::ErrorOperand;
            case TypeKind::Void: return TypeProblem::VoidPointee;
            case TypeKind::Ref: return TypeProblem::RefToRef;
            case TypeKind::NullType:
            case TypeKind::IntLiteral:
            case TypeKind::FloatLiteral:
            case TypeKind::RuneLiteral:
                return TypeProblem::InvalidOperand;
            default: return TypeProblem::None;
        }
    }
    static TypeProblem ptr_problem(const Type* pointee) {
        if (!pointee) return TypeProblem::InvalidOperand;
        switch (pointee->kind) {
            case TypeKind::Error: return TypeProblem::ErrorOperand;
            case TypeKind::NullType:
            case TypeKind::IntLiteral:
            case TypeKind::FloatLiteral:
            case TypeKind::RuneLiteral:
                return TypeProblem::InvalidOperand;
            default: return TypeProblem::None;   // void is allowed
        }
    }
    // The element only needs to be a possible element: whether it is sized is a
    // layout question, because `[N]%B` may be formed before %B is completed.
    static TypeProblem array_problem(uint64_t length, const Type* element) {
        if (!element) return TypeProblem::InvalidOperand;
        switch (element->kind) {
            case TypeKind::Error: return TypeProblem::ErrorOperand;
            case TypeKind::Void: return TypeProblem::VoidElement;
            case TypeKind::NullType:
            case TypeKind::IntLiteral:
            case TypeKind::FloatLiteral:
            case TypeKind::RuneLiteral:
                return TypeProblem::InvalidOperand;
            default: break;
        }
        return length == 0 ? TypeProblem::ZeroLength : TypeProblem::None;
    }

    // Interned builders. They return the Error type when the matching
    // `*_problem` is not None.
    const Type* ref(bool is_mut, const Type* pointee) {
        if (ref_problem(pointee) != TypeProblem::None) return error_type();
        auto [it, inserted] = refs_.try_emplace({pointee, is_mut}, nullptr);
        if (inserted) it->second = adopt(new RefType(is_mut, pointee));
        return it->second;
    }
    const Type* ptr(bool is_mut, const Type* pointee) {
        if (ptr_problem(pointee) != TypeProblem::None) return error_type();
        auto [it, inserted] = ptrs_.try_emplace({pointee, is_mut}, nullptr);
        if (inserted) it->second = adopt(new PtrType(is_mut, pointee));
        return it->second;
    }
    const Type* array(uint64_t length, const Type* element) {
        if (array_problem(length, element) != TypeProblem::None) return error_type();
        auto [it, inserted] = arrays_.try_emplace({element, length}, nullptr);
        if (inserted) it->second = adopt(new ArrayType(length, element));
        return it->second;
    }

    // --- Structs ------------------------------------------------------------

    // A new, incomplete struct. Identity is the declaration: every call makes a
    // distinct type, even for an identical name and module, so duplicate
    // declarations are the symbol layer's to reject. `name` has no '%' sigil.
    StructType* create_struct(std::string name, std::string module) {
        auto* created = new StructType(std::move(name), std::move(module));
        adopt(created);
        structs_.push_back(created);
        return created;
    }

    // Completes `type` exactly once, after its field types are resolved. It never
    // leaves the struct incomplete: an offending field keeps its slot but its
    // type is replaced by Error, so later uses stay quiet, and the problems are
    // returned for the analyser to report. An empty list means no problems.
    //
    //  * Fields may refer to structs that are still incomplete (`[3]%B`, or `%B`
    //    by value); is_sized() stays false until they complete too. A by-value
    //    cycle is reported by whichever struct of the cycle completes last.
    //  * Recursion through `*%T` or `&%T` is fine. Empty structs are fine, except
    //    with the C layout attribute.
    //  * A field whose type is already Error is accepted without a report.
    std::vector<StructIssue> complete_struct(StructType* type, std::vector<StructField> fields,
                                             LayoutAttribute layout = LayoutAttribute::Default) {
        assert(type && !type->is_complete());
        std::vector<StructIssue> issues;
        std::unordered_set<std::string_view> seen;
        for (size_t i = 0; i < fields.size(); ++i) {
            StructField& f = fields[i];
            if (!seen.insert(f.name).second) {
                issues.push_back({StructProblem::DuplicateField, i});
                f.type = error_type();
                continue;
            }
            const Type* t = f.type;
            if (!t || t->kind == TypeKind::Void || t->kind == TypeKind::NullType || is_literal(t)) {
                issues.push_back({StructProblem::InvalidFieldType, i});
                f.type = error_type();
            } else if (contains_by_value(t, type)) {
                issues.push_back({StructProblem::SelfContaining, i});
                f.type = error_type();
            }
        }
        if (layout == LayoutAttribute::C && fields.empty()) {
            issues.push_back({StructProblem::EmptyCLayout, 0});
        }
        type->complete(std::move(fields), layout);
        return issues;
    }

    // All structs, in creation order.
    const std::vector<StructType*>& structs() const { return structs_; }

private:
    static constexpr size_t kKindCount = static_cast<size_t>(TypeKind::RuneLiteral) + 1;

    static constexpr bool is_composite(TypeKind k) {
        return k == TypeKind::Ref || k == TypeKind::Ptr || k == TypeKind::Array || k == TypeKind::Struct;
    }

    struct KeyHash {
        template <class A, class B>
        size_t operator()(const std::pair<A, B>& p) const {
            return std::hash<A>{}(p.first) * 31u ^ std::hash<B>{}(p.second);
        }
    };

    template <class T>
    T* adopt(T* type) {
        storage_.emplace_back(type);
        return type;
    }

    std::vector<TypeOwner> storage_;
    std::array<const Type*, kKindCount> primitives_{};
    std::unordered_map<std::pair<const Type*, bool>, const Type*, KeyHash> refs_;
    std::unordered_map<std::pair<const Type*, bool>, const Type*, KeyHash> ptrs_;
    std::unordered_map<std::pair<const Type*, uint64_t>, const Type*, KeyHash> arrays_;
    std::vector<StructType*> structs_;
};

} // namespace xenon::semantic