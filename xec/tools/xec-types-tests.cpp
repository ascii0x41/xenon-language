#include "semantic/types/const_value.h"

#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace xenon::semantic::tests {
namespace {

void require(bool condition, std::string_view message) {
    if (!condition) throw std::runtime_error(std::string(message));
}

void test_type_queries() {
    using enum TypeKind;
    require(is_integer(I8) && is_integer(Usize), "integer kind predicates failed");
    require(is_signed_integer(Isize) && !is_signed_integer(U32), "signed integer predicate failed");
    require(is_unsigned_integer(U64) && !is_unsigned_integer(I64), "unsigned integer predicate failed");
    require(is_float(F32) && is_numeric(F64) && !is_numeric(Bool), "numeric predicates failed");
    require(fixed_integer_bits(I16) == 16 && !fixed_integer_bits(Isize),
            "fixed integer widths failed");
    require(kind_name(Rune) == "rune" && kind_name(Ref) == "reference",
            "type kind names failed");
    require(fixed_size_bytes(Bool) == 1 && fixed_size_bytes(F64) == 8,
            "fixed type sizes failed");
    require(!is_unicode_scalar(0xD800) && is_unicode_scalar(0x10FFFF),
            "Unicode scalar checks failed");
}

void test_type_registry() {
    TypeRegistry registry;
    const Type* i32 = registry.find_primitive("i32");
    const Type* f64 = registry.find_primitive("f64");
    require(i32 && i32 == registry.primitive(TypeKind::I32), "primitive lookup failed");
    require(!registry.find_primitive("not-a-type"), "unknown primitive was found");

    const Type* ref = registry.ref(false, i32);
    require(ref == registry.ref(false, i32), "references were not interned");
    require(ref != registry.ref(true, i32), "reference mutability was ignored");
    require(registry.ref(false, ref) == registry.error_type(), "reference-to-reference was accepted");
    require(registry.ref(false, registry.void_type()) == registry.error_type(),
            "reference-to-void was accepted");

    const Type* void_ptr = registry.ptr(false, registry.void_type());
    require(void_ptr == registry.ptr(false, registry.void_type()), "pointers were not interned");
    require(as_ptr(void_ptr) && is_opaque_ptr(void_ptr), "void pointer was not recognized");
    require(registry.array(0, i32) == registry.error_type(), "zero-length array was accepted");
    require(registry.array(3, f64) == registry.array(3, f64), "arrays were not interned");
    require(registry.array(3, f64) != registry.array(4, f64), "array length was ignored");

    const StructType* first = registry.create_struct("Point", "geometry");
    const StructType* second = registry.create_struct("Point", "geometry");
    require(first != second, "struct identity was structural instead of nominal");
    require(to_string(first, true) == "geometry.%Point", "qualified struct display failed");
}

void test_struct_completion() {
    TypeRegistry registry;
    StructType* node = registry.create_struct("Node", "tests");
    require(!is_sized(node), "incomplete struct was sized");
    const Type* node_ref = registry.ref(false, node);
    auto issues = registry.complete_struct(node, {{"next", node_ref, false, {}}});
    require(issues.empty() && is_sized(node), "reference-recursive struct did not complete");
    require(node->field_index("next") == 0 && node->find_field("missing") == nullptr,
            "struct field lookup failed");

    StructType* direct_cycle = registry.create_struct("DirectCycle", "tests");
    issues = registry.complete_struct(direct_cycle, {{"self", direct_cycle, false, {}}});
    require(issues.size() == 1 && issues[0].problem == StructProblem::SelfContaining,
            "direct by-value recursion was not rejected");

    StructType* array_cycle = registry.create_struct("ArrayCycle", "tests");
    const Type* self_array = registry.array(2, array_cycle);
    issues = registry.complete_struct(array_cycle, {{"items", self_array, false, {}}});
    require(issues.size() == 1 && issues[0].problem == StructProblem::SelfContaining,
            "array-mediated by-value recursion was not rejected");

    StructType* invalid_fields = registry.create_struct("InvalidFields", "tests");
    issues = registry.complete_struct(invalid_fields, {
        {"same", registry.primitive(TypeKind::I32), false, {}},
        {"same", registry.primitive(TypeKind::I64), false, {}},
        {"void_value", registry.void_type(), false, {}},
    });
    require(issues.size() == 2 &&
            issues[0].problem == StructProblem::DuplicateField &&
            issues[1].problem == StructProblem::InvalidFieldType,
            "invalid struct fields were not diagnosed");

    StructType* empty_c = registry.create_struct("EmptyC", "tests");
    issues = registry.complete_struct(empty_c, {}, LayoutAttribute::C);
    require(issues.size() == 1 && issues[0].problem == StructProblem::EmptyCLayout,
            "empty C-layout struct was accepted");
}

void test_layout() {
    TypeRegistry registry;
    const Type* u8 = registry.primitive(TypeKind::U8);
    const Type* u16 = registry.primitive(TypeKind::U16);
    const Type* u32 = registry.primitive(TypeKind::U32);
    LayoutEngine layout({32, 4, 0});
    require(layout.size_of(registry.primitive(TypeKind::Usize)) == 4,
            "usize layout did not use target pointer width");
    require(layout.size_of(registry.primitive(TypeKind::Str)) == 8,
            "string view layout was incorrect");
    require(layout.size_of(registry.array(3, u16)) == 6 &&
            layout.align_of(registry.array(3, u16)) == 2,
            "array layout was incorrect");

    StructType* record = registry.create_struct("Record", "tests");
    const auto issues = registry.complete_struct(record, {
        {"tag", u8, false, {}},
        {"value", u32, false, {}},
    }, LayoutAttribute::C);
    require(issues.empty(), "valid C-layout struct had completion issues");
    const StructLayout* record_layout = layout.struct_layout(record);
    require(record_layout && record_layout->layout.size == 8 &&
            record_layout->layout.align == 4 && record_layout->fields.size() == 2 &&
            record_layout->fields[1].offset == 4,
            "C struct field offsets or aggregate layout were incorrect");

    const auto overflow = align_up(std::numeric_limits<ByteSize>::max(), 8);
    require(!overflow, "alignment overflow was not detected");
    const Type* oversized = registry.array(8192, registry.primitive(TypeKind::U64));
    LayoutEngine narrow_layout({16, 8, 0});
    require(narrow_layout.layout_of(oversized).failure == LayoutFailure::TooLarge,
            "array exceeding target usize was accepted");
    require(layout.layout_of(registry.int_literal()).failure == LayoutFailure::Unsized,
            "provisional literal type was sized");
}

void test_conversions() {
    TypeRegistry registry;
    const Type* i8 = registry.primitive(TypeKind::I8);
    const Type* i32 = registry.primitive(TypeKind::I32);
    const Type* i64 = registry.primitive(TypeKind::I64);
    const Type* u8 = registry.primitive(TypeKind::U8);
    const Type* u32 = registry.primitive(TypeKind::U32);
    const Type* f32 = registry.primitive(TypeKind::F32);
    const Type* f64 = registry.primitive(TypeKind::F64);

    const Conversion widening = implicit_conversion(u8, u32);
    require(widening.kind == ConversionKind::Widening && widening.doublings == 2,
            "integer widening rank was incorrect");
    require(!can_implicitly_convert(i32, u32), "implicit signedness conversion was accepted");
    require(implicit_conversion(f32, f64).doublings == 1, "float widening failed");
    require(compare_conversions(implicit_conversion(i32, i32), widening) == ConversionOrder::Better,
            "exact conversion did not outrank widening");
    require(literal_accepts(registry.int_literal(), f64) &&
            !literal_accepts(registry.float_literal(), i32),
            "literal context acceptance failed");
    require(default_literal_type(registry, registry.int_literal()) == i32,
            "integer literal default type was incorrect");
    require(unify_literal_types(registry, registry.int_literal(), registry.float_literal()) ==
            registry.float_literal(), "integer/float literal unification failed");
    require(common_type(registry, registry.int_literal(), f64) == f64,
            "literal common type resolution failed");

    const Type* mutable_ref = registry.ref(true, i32);
    const Type* immutable_ref = registry.ref(false, i32);
    require(implicit_conversion(mutable_ref, immutable_ref).gives_up == kGivesUpMutability,
            "mutable reference weakening failed");
    require(read_type(mutable_ref) == i32, "reference read type failed");
    require(!can_implicitly_convert(registry.ptr(false, i32), registry.ptr(true, i32)),
            "pointer conversion gained mutability");
    require(common_type(registry, registry.null_type(), registry.ptr(false, i32)) ==
            registry.ptr(false, i32), "nullptr pointer common type failed");

    require(check_cast(ExplicitCast::Bitcast, i32, f32) == CastVerdict::Allowed,
            "equal-width bitcast was rejected");
    require(check_cast(ExplicitCast::Bitcast, i32, f64) == CastVerdict::Disallowed,
            "unequal-width bitcast was accepted");
    require(check_cast(ExplicitCast::Cast, registry.ptr(false, i32),
                       registry.ptr(true, i32)) == CastVerdict::WouldGainMutability,
            "pointer cast gaining mutability was not rejected");
    require(check_cast(ExplicitCast::Cast, registry.ptr(true, i32),
                       registry.ptr(false, i64)) == CastVerdict::Allowed,
            "pointer-to-pointer cast was rejected");
    require(is_cast_allowed(ExplicitCast::Truncate, i64, i8),
            "integer truncation cast was rejected");
}

void test_constant_values() {
    TypeRegistry registry;
    const Type* i8 = registry.primitive(TypeKind::I8);
    const Type* i32 = registry.primitive(TypeKind::I32);
    const Type* f32 = registry.primitive(TypeKind::F32);
    LayoutEngine layout({64, 8, 0});

    require(fits_integer(IntValue::from_i64(-128), i8, 64) &&
            fits_integer(IntValue::from_i64(127), i8, 64) &&
            !fits_integer(IntValue::from_i64(128), i8, 64),
            "signed integer range checks failed");
    require(is_char_value(127) && !is_char_value(128) &&
            is_unicode_scalar(0x10FFFF) && !is_unicode_scalar(0xDFFF),
            "character and rune range checks failed");

    const auto truncated = convert_const(ExplicitCast::Truncate,
        ConstValue::of_integer(i32, IntValue::from_i64(257)), i8, layout);
    require(truncated.ok() && truncated.value->as_integer() == IntValue::from_i64(1),
            "integer truncation produced the wrong value");
    const auto saturated = convert_const(ExplicitCast::Saturate,
        ConstValue::of_integer(i32, IntValue::from_i64(200)), i8, layout);
    require(saturated.ok() && saturated.value->as_integer() == IntValue::from_i64(127),
            "integer saturation produced the wrong value");

    const auto rejected_char = convert_const(ExplicitCast::Cast,
        ConstValue::of_integer(i32, IntValue::from_i64(128)),
        registry.primitive(TypeKind::Char), layout);
    require(rejected_char.status == ConstCastStatus::NotRepresentable,
            "out-of-range char conversion was accepted");

    const auto bitcast = convert_const(ExplicitCast::Bitcast,
        ConstValue::of_integer(i32, IntValue::from_bits(0x3F800000, 32, false)), f32, layout);
    require(bitcast.ok() && bitcast.value->as_float_bits() == 0x3F800000,
            "integer-to-float bitcast changed the bits");

    const Type* void_ptr = registry.ptr(false, registry.void_type());
    const Type* i32_ptr = registry.ptr(false, i32);
    const auto misaligned = convert_const(ExplicitCast::Cast,
        ConstValue::of_pointer(void_ptr, 3), i32_ptr, layout);
    const auto aligned = convert_const(ExplicitCast::Cast,
        ConstValue::of_pointer(void_ptr, 4), i32_ptr, layout);
    require(misaligned.status == ConstCastStatus::Misaligned,
            "misaligned pointer cast was accepted");
    require(aligned.ok() && aligned.value->as_address() == 4,
            "aligned pointer cast failed");

    StructType* incomplete = registry.create_struct("Incomplete", "tests");
    const auto unavailable = convert_const(ExplicitCast::Cast,
        ConstValue::of_pointer(void_ptr, 8), registry.ptr(false, incomplete), layout);
    require(unavailable.status == ConstCastStatus::LayoutUnavailable,
            "cast to an incomplete pointee did not report unavailable layout");
}

bool run(std::string_view name, void (*test)()) {
    try {
        test();
        std::cout << "[pass] " << name << '\n';
        return true;
    } catch (const std::exception& error) {
        std::cerr << "[fail] " << name << ": " << error.what() << '\n';
        return false;
    }
}

} // namespace
} // namespace xenon::semantic::tests

int main() {
    using namespace xenon::semantic::tests;
    const bool type_queries = run("type queries", test_type_queries);
    const bool type_registry = run("type registry", test_type_registry);
    const bool struct_completion = run("struct completion", test_struct_completion);
    const bool layout = run("layout", test_layout);
    const bool conversions = run("conversions", test_conversions);
    const bool constant_values = run("constant values", test_constant_values);
    const bool passed = type_queries && type_registry && struct_completion &&
                        layout && conversions && constant_values;
    if (!passed) return 1;
    std::cout << "All Xenon semantic type tests passed.\n";
    return 0;
}
