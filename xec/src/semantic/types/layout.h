#pragma once

// semantic/types/layout.h
//
// Size, alignment and field offsets. Types themselves know nothing about the
// target (types.h); everything that depends on it lives here, behind a
// LayoutEngine built for one target.
//
//   * Computed lazily and cached; only complete, sized types have a layout.
//   * Sizes: fixed widths as named in the draft (Primitives > Sizes);
//     usize/isize/pointers/references are one word; `str` is two words; arrays
//     are N * size(T) with no padding and the alignment of T.
//   * Alignment is target-defined and never exceeds the size (nor the target's
//     `max_alignment`).
//   * `$[layout("C")]`: declaration order, each field at the next multiple of its
//     alignment, size rounded up to the struct's alignment.
//   * Default layout: the language leaves it unspecified. [OPEN-4] v0.1 uses the
//     same algorithm as C (declaration order, natural alignment) and tests must
//     not depend on it. The only place that would change is `layout_struct`.
//
// `$sizeof` and `$alignof` read this layer, so constant evaluation depends on the
// target. That is fine: the target is an analyser input.

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include "semantic/types/types.h"

namespace xenon::semantic {

using ByteSize = uint64_t;
using Alignment = uint64_t;

// The target facts the type layer needs, taken from the resolved target.
struct TargetInfo {
    unsigned pointer_width = 64;   // 16, 32 or 64: width of usize/isize/pointers
    Alignment max_alignment = 8;   // alignment of a scalar is min(size, max_alignment)
    uint64_t null_address = 0;     // address held by a null pointer

    bool is_valid() const {
        return is_valid_pointer_width(pointer_width) && max_alignment != 0 &&
               (max_alignment & (max_alignment - 1)) == 0;
    }
    ByteSize word_size() const { return pointer_width / 8; }
    uint64_t usize_max() const {
        return pointer_width == 64 ? UINT64_MAX : (uint64_t{1} << pointer_width) - 1;
    }
};

// Size in bytes of a type whose size does not depend on the target: the
// fixed-width integers, floats, bool, char and rune. nullopt for everything else
// (isize/usize, pointers, str and aggregates depend on the target or on fields).
constexpr std::optional<ByteSize> fixed_size_bytes(TypeKind k) {
    switch (k) {
        case TypeKind::I8: case TypeKind::U8: case TypeKind::Bool: case TypeKind::Char: return 1;
        case TypeKind::I16: case TypeKind::U16: return 2;
        case TypeKind::I32: case TypeKind::U32: case TypeKind::F32: case TypeKind::Rune: return 4;
        case TypeKind::I64: case TypeKind::U64: case TypeKind::F64: return 8;
        default: return std::nullopt;
    }
}

// Round `value` up to a multiple of `alignment` (a power of two). nullopt on
// overflow.
inline std::optional<ByteSize> align_up(ByteSize value, Alignment alignment) {
    assert(alignment != 0 && (alignment & (alignment - 1)) == 0);
    const ByteSize mask = alignment - 1;
    if (value > UINT64_MAX - mask) return std::nullopt;
    return (value + mask) & ~mask;
}

struct TypeLayout {
    ByteSize size = 0;
    Alignment align = 1;
};

struct FieldLayout {
    size_t index = 0;   // index into StructType::fields()
    ByteSize offset = 0;
    ByteSize size = 0;
    Alignment align = 1;
};

struct StructLayout {
    TypeLayout layout;
    std::vector<FieldLayout> fields;   // fields[i] describes StructType::fields()[i]
};

enum class LayoutFailure : uint8_t {
    None,
    Unsized,    // void, nulltype, Error, a literal type, an incomplete struct, or a
                // struct/array containing one. May succeed later (a struct may
                // complete), so it is never cached.
    TooLarge,   // the size does not fit in usize on this target
};

struct LayoutResult {
    TypeLayout layout;
    LayoutFailure failure = LayoutFailure::None;
    bool ok() const { return failure == LayoutFailure::None; }
};

class LayoutEngine {
public:
    explicit LayoutEngine(TargetInfo target) : target_(target) { assert(target.is_valid()); }
    LayoutEngine(const LayoutEngine&) = delete;
    LayoutEngine& operator=(const LayoutEngine&) = delete;

    const TargetInfo& target() const { return target_; }

    LayoutResult layout_of(const Type* type) {
        if (!type) return fail(LayoutFailure::Unsized);
        switch (type->kind) {
            case TypeKind::Struct:
            case TypeKind::Array: {
                if (auto it = cache_.find(type); it != cache_.end()) return it->second.result;
                break;
            }
            default:
                return scalar_layout(type);
        }
        Entry entry = type->kind == TypeKind::Struct
            ? layout_struct(static_cast<const StructType*>(type))
            : layout_array(static_cast<const ArrayType*>(type));
        const LayoutResult result = entry.result;
        // An Unsized answer can change once an incomplete struct completes.
        if (result.failure != LayoutFailure::Unsized) cache_.emplace(type, std::move(entry));
        return result;
    }

    std::optional<ByteSize> size_of(const Type* type) {
        auto r = layout_of(type);
        return r.ok() ? std::optional<ByteSize>(r.layout.size) : std::nullopt;
    }
    std::optional<Alignment> align_of(const Type* type) {
        auto r = layout_of(type);
        return r.ok() ? std::optional<Alignment>(r.layout.align) : std::nullopt;
    }

    // Field offsets of a struct, or nullptr if it has no layout. The pointer
    // stays valid for the life of the engine.
    const StructLayout* struct_layout(const StructType* type) {
        if (!layout_of(type).ok()) return nullptr;
        return &cache_.at(type).fields_layout;
    }

private:
    struct Entry {
        LayoutResult result;
        StructLayout fields_layout;   // meaningful for structs only
    };

    static LayoutResult fail(LayoutFailure why) { return LayoutResult{{}, why}; }
    static LayoutResult success(ByteSize size, Alignment align) {
        return LayoutResult{{size, align}, LayoutFailure::None};
    }

    Alignment scalar_align(ByteSize size) const { return std::min<Alignment>(size, target_.max_alignment); }

    LayoutResult scalar_layout(const Type* type) const {
        const ByteSize word = target_.word_size();
        switch (type->kind) {
            case TypeKind::Isize: case TypeKind::Usize:
            case TypeKind::Ref: case TypeKind::Ptr:
                return success(word, scalar_align(word));
            case TypeKind::Str:
                return success(2 * word, scalar_align(word));
            case TypeKind::Void: case TypeKind::NullType: case TypeKind::Error:
            case TypeKind::IntLiteral: case TypeKind::FloatLiteral: case TypeKind::RuneLiteral:
                return fail(LayoutFailure::Unsized);
            default: {
                auto size = fixed_size_bytes(type->kind);
                assert(size);
                return success(*size, scalar_align(*size));
            }
        }
    }

    Entry layout_array(const ArrayType* type) {
        Entry entry;
        const LayoutResult elem = layout_of(type->element());
        if (!elem.ok()) { entry.result = fail(elem.failure); return entry; }
        const uint64_t n = type->length();
        if (elem.layout.size != 0 && n > target_.usize_max() / elem.layout.size) {
            entry.result = fail(LayoutFailure::TooLarge);
            return entry;
        }
        entry.result = success(elem.layout.size * n, elem.layout.align);
        return entry;
    }

    // Same algorithm for both layout attributes in v0.1 (see the header note).
    Entry layout_struct(const StructType* type) {
        Entry entry;
        if (!type->is_complete()) { entry.result = fail(LayoutFailure::Unsized); return entry; }

        ByteSize offset = 0;
        Alignment max_align = 1;
        std::vector<FieldLayout>& out = entry.fields_layout.fields;
        out.reserve(type->fields().size());
        for (size_t i = 0; i < type->fields().size(); ++i) {
            const LayoutResult f = layout_of(type->fields()[i].type);
            if (!f.ok()) { out.clear(); entry.result = fail(f.failure); return entry; }
            auto placed = align_up(offset, f.layout.align);
            if (!placed || *placed > UINT64_MAX - f.layout.size) {
                out.clear();
                entry.result = fail(LayoutFailure::TooLarge);
                return entry;
            }
            out.push_back(FieldLayout{i, *placed, f.layout.size, f.layout.align});
            offset = *placed + f.layout.size;
            max_align = std::max(max_align, f.layout.align);
        }
        auto size = align_up(offset, max_align);
        if (!size || *size > target_.usize_max()) {
            out.clear();
            entry.result = fail(LayoutFailure::TooLarge);
            return entry;
        }
        entry.fields_layout.layout = {*size, max_align};
        entry.result = success(*size, max_align);
        return entry;
    }

    TargetInfo target_;
    std::unordered_map<const Type*, Entry> cache_;
};

} // namespace xenon::semantic