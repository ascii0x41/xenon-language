// semantic/tests/intrinsics_test.cpp
#include "semantic/analyser/const_folder.h"
#include "semantic/analyser/intrinsics.h"
#include <cstdio>
#include <cmath>
#include <limits>
using namespace xenon::semantic;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

int main() {
    TypeRegistry reg;
    LayoutEngine layout(TargetInfo{});
    const unsigned pw = layout.target().pointer_width;
    auto P = [&](TypeKind k) { return reg.primitive(k); };
    using K = TypeKind;

    // the table is complete and consistent
    for (size_t i = 0; i < kIntrinsics.size(); ++i) {
        CHECK(static_cast<size_t>(kIntrinsics[i].id) == i);          // indexed by enum value
        CHECK(&info_of(kIntrinsics[i].id) == &kIntrinsics[i]);
        CHECK(find_intrinsic(kIntrinsics[i].name) == &kIntrinsics[i]);
        CHECK(!kIntrinsics[i].name.empty() && std::islower(static_cast<unsigned char>(kIntrinsics[i].name[0])));
    }
    CHECK(find_intrinsic("nope") == nullptr && !is_intrinsic_name("Max") && is_intrinsic_name("max"));
    CHECK(find_call_intrinsic("volatile_read") && !find_call_intrinsic("ref") && !find_call_intrinsic("sizeof"));
    // `mod`, `modulo` and power are runtime functions
    CHECK(!is_intrinsic_name("mod") && !is_intrinsic_name("modulo") && !is_intrinsic_name("pow"));
    // constness and unsafety follow the draft
    CHECK(info_of(Intrinsic::Sizeof).constness == ConstUse::Always && info_of(Intrinsic::Min).constness == ConstUse::Always);
    CHECK(info_of(Intrinsic::Cast).constness == ConstUse::IfOperandsConstant);
    for (Intrinsic i : {Intrinsic::Ref, Intrinsic::Ptr, Intrinsic::VolatileRead, Intrinsic::VolatileWrite}) CHECK(info_of(i).constness == ConstUse::Never);
    CHECK(info_of(Intrinsic::VolatileRead).needs_unsafe && info_of(Intrinsic::VolatileWrite).needs_unsafe && !info_of(Intrinsic::Ref).needs_unsafe);
    CHECK(info_of(Intrinsic::Ref).needs_reference_context && !info_of(Intrinsic::Ptr).needs_reference_context);

    // limits
    auto iv = [&](Intrinsic id, K k) { return limit_value(id, P(k), pw)->as_integer(); };
    CHECK(*iv(Intrinsic::Min, K::I8).to_i64() == -128 && *iv(Intrinsic::Max, K::I8).to_i64() == 127);
    CHECK(*iv(Intrinsic::Min, K::U32).to_i64() == 0 && iv(Intrinsic::Max, K::U64).magnitude == 0xFFFF'FFFF'FFFF'FFFFull);
    CHECK(*iv(Intrinsic::Min, K::I64).to_i64() == std::numeric_limits<int64_t>::min());
    CHECK(iv(Intrinsic::Max, K::Usize).magnitude == (pw == 64 ? ~0ull : 0xFFFF'FFFFull));
    auto fv = [&](Intrinsic id, K k) { return detail::float_value(*limit_value(id, P(k), pw)); };
    CHECK(fv(Intrinsic::Max, K::F64) == std::numeric_limits<double>::max() && fv(Intrinsic::Min, K::F64) == -fv(Intrinsic::Max, K::F64));
    CHECK(fv(Intrinsic::Max, K::F32) == (double)std::numeric_limits<float>::max());
    CHECK(fv(Intrinsic::Tiny, K::F64) == std::numeric_limits<double>::min() && fv(Intrinsic::Tiny, K::F32) == (double)std::numeric_limits<float>::min());
    CHECK(fv(Intrinsic::Epsilon, K::F64) == std::numeric_limits<double>::epsilon() && fv(Intrinsic::Epsilon, K::F32) == (double)std::numeric_limits<float>::epsilon());
    CHECK(limit_value(Intrinsic::Tiny, P(K::I32), pw) == std::nullopt);       // floats only
    CHECK(limit_value(Intrinsic::Epsilon, P(K::U8), pw) == std::nullopt);
    CHECK(limit_value(Intrinsic::Min, P(K::Bool), pw) == std::nullopt);
    CHECK(limit_value(Intrinsic::Max, P(K::Str), pw) == std::nullopt);
    CHECK(limit_value(Intrinsic::Sizeof, P(K::I32), pw) == std::nullopt);     // not a limit
    CHECK(limit_intrinsic(Intrinsic::Max) && !limit_intrinsic(Intrinsic::Ref));

    // sizeof / alignof
    {
        SizeOrAlign sz = size_or_align_value(Intrinsic::Sizeof, layout, reg, P(K::U32));
        SizeOrAlign al = size_or_align_value(Intrinsic::Alignof, layout, reg, P(K::U32));
        CHECK(sz.value && *sz.value->as_integer().to_u64() == 4 && sz.value->type() == P(K::Usize));
        CHECK(al.value && *al.value->as_integer().to_u64() == 4);
        SizeOrAlign v = size_or_align_value(Intrinsic::Sizeof, layout, reg, P(K::Void));
        CHECK(!v.value && v.failure != LayoutFailure::None);
        SizeOrAlign arr = size_or_align_value(Intrinsic::Sizeof, layout, reg, reg.array(5, P(K::U16)));
        CHECK(arr.value && *arr.value->as_integer().to_u64() == 10);
    }

    // casts
    CHECK(cast_kind_of(Intrinsic::Saturate) == ExplicitCast::Saturate && !cast_kind_of(Intrinsic::Ref));

    // $ref / $ptr
    using C = tast::Category;
    const Type* i32 = P(K::I32);
    {
        AddressResult r = address_of(reg, true, false, i32, C::Place);
        CHECK(r.ok() && r.type == reg.ref(false, i32) && r.form == AddressForm::OfPlace);
        r = address_of(reg, true, true, i32, C::MutPlace);
        CHECK(r.ok() && r.type == reg.ref(true, i32));
        r = address_of(reg, false, false, i32, C::Place);
        CHECK(r.ok() && r.type == reg.ptr(false, i32));
        r = address_of(reg, false, true, i32, C::MutPlace);
        CHECK(r.ok() && r.type == reg.ptr(true, i32));
        // `$ref(1)`, `$ref(a + b)`: not places
        CHECK(address_of(reg, true, false, i32, C::Value).error == AddressError::NotAPlace);
        CHECK(address_of(reg, false, false, P(K::Str), C::Value).error == AddressError::NotAPlace);
        // `mut` needs a mutable place
        CHECK(address_of(reg, true, true, i32, C::Place).error == AddressError::NeedsMutablePlace);
        CHECK(address_of(reg, false, true, i32, C::Place).error == AddressError::NeedsMutablePlace);
        // `$ref(void place)` cannot exist
        CHECK(address_of(reg, true, false, P(K::Void), C::Place).error == AddressError::UnsizedOperand);
        // references: `$ref(r)` copies r, `$ptr(r)` points at the referent; no `&&T`
        const Type* r_shared = reg.ref(false, i32);
        const Type* r_mut = reg.ref(true, i32);
        r = address_of(reg, true, false, r_shared, C::Value);
        CHECK(r.ok() && r.type == r_shared && r.form == AddressForm::CopyOfRef);
        r = address_of(reg, false, false, r_shared, C::Place);
        CHECK(r.ok() && r.type == reg.ptr(false, i32) && r.form == AddressForm::ThroughRef);
        r = address_of(reg, false, true, r_mut, C::Place);
        CHECK(r.ok() && r.type == reg.ptr(true, i32));
        CHECK(address_of(reg, true, true, r_shared, C::Place).error == AddressError::NeedsMutablePlace);
        r = address_of(reg, true, true, r_mut, C::Place);
        CHECK(r.ok() && r.type == r_mut);
        // an Error operand is absorbed silently
        r = address_of(reg, true, false, reg.error_type(), C::Value);
        CHECK(r.ok() && is_error(r.type));
    }

    // volatile access
    {
        const Type* pc = reg.ptr(false, i32);
        const Type* pm = reg.ptr(true, i32);
        VolatileResult r = volatile_access(reg, Intrinsic::VolatileRead, pc);
        CHECK(r.ok() && r.result_type == i32 && r.value_type == i32);
        r = volatile_access(reg, Intrinsic::VolatileRead, pm);
        CHECK(r.ok() && r.result_type == i32);
        r = volatile_access(reg, Intrinsic::VolatileWrite, pm);
        CHECK(r.ok() && r.value_type == i32 && is_void(r.result_type));
        CHECK(volatile_access(reg, Intrinsic::VolatileWrite, pc).error == VolatileError::NeedsMutPointer);
        CHECK(volatile_access(reg, Intrinsic::VolatileRead, i32).error == VolatileError::NotAPointer);
        CHECK(volatile_access(reg, Intrinsic::VolatileRead, reg.ref(false, i32)).error == VolatileError::NotAPointer);
        CHECK(volatile_access(reg, Intrinsic::VolatileRead, reg.ptr(false, P(K::Void))).error == VolatileError::OpaquePointer);
        CHECK(volatile_access(reg, Intrinsic::VolatileRead, reg.ptr(false, P(K::Bool))).error == VolatileError::NotNumeric);
        CHECK(volatile_access(reg, Intrinsic::VolatileRead, reg.ptr(true, P(K::Str))).error == VolatileError::NotNumeric);
        CHECK(is_error(volatile_access(reg, Intrinsic::VolatileRead, reg.error_type()).result_type));
    }

    std::printf(failures ? "%d FAILED\n" : "intrinsics ok\n", failures);
    return failures != 0;
}
