#include "semantic/analyser/const_folder.h"
#include <cstdio>
#include <cmath>
using namespace xenon::semantic;
namespace T = xenon::semantic::tast;
using xenon::source::Span;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

TypeRegistry reg;
LayoutEngine layout(TargetInfo{});
ConstFolder folder(reg, layout);

const Type* ty(TypeKind k) { return reg.primitive(k); }
T::Own<T::Expr> I(TypeKind k, int64_t v) { return T::make<T::Const>(Span{}, ConstValue::of_integer(ty(k), IntValue::from_i64(v))); }
T::Own<T::Expr> U(TypeKind k, uint64_t v) { return T::make<T::Const>(Span{}, ConstValue::of_integer(ty(k), IntValue::from_u64(v))); }
T::Own<T::Expr> F64(double d) { return T::make<T::Const>(Span{}, ConstValue::of_float_bits(ty(TypeKind::F64), double_to_float_bits(TypeKind::F64, d))); }
T::Own<T::Expr> F32(double d) { return T::make<T::Const>(Span{}, ConstValue::of_float_bits(ty(TypeKind::F32), double_to_float_bits(TypeKind::F32, d))); }
T::Own<T::Expr> B(bool b) { return T::make<T::Const>(Span{}, ConstValue::of_bool(ty(TypeKind::Bool), b)); }

T::Own<T::Expr> bin(T::BinaryOp op, T::Own<T::Expr> l, T::Own<T::Expr> r, const Type* t = nullptr) {
    const Type* rt = t ? t : l->type;
    return T::make<T::Binary>(Span{}, rt, op, std::move(l), std::move(r));
}
T::Own<T::Expr> cmp(T::BinaryOp op, T::Own<T::Expr> l, T::Own<T::Expr> r) {
    return bin(op, std::move(l), std::move(r), ty(TypeKind::Bool));
}
template <class P> FoldResult fold(const P& e) { return folder.fold(*e); }
int64_t as_i64(const FoldResult& r) { return *r.value->as_integer().to_i64(); }
double as_f(const FoldResult& r) { return detail::float_value(*r.value); }
using Op = T::BinaryOp;
using K = TypeKind;

int main() {
    // integer arithmetic
    CHECK(as_i64(fold(bin(Op::Add, I(K::I32, 2), I(K::I32, 3)))) == 5);
    CHECK(as_i64(fold(bin(Op::Sub, I(K::I32, 2), I(K::I32, 3)))) == -1);
    CHECK(as_i64(fold(bin(Op::Mul, I(K::I32, -4), I(K::I32, 3)))) == -12);
    CHECK(as_i64(fold(bin(Op::Div, I(K::I32, -7), I(K::I32, 2)))) == -3);   // truncates toward zero
    // overflow is an error, never a wrap
    CHECK(fold(bin(Op::Add, I(K::I8, 127), I(K::I8, 1))).error.kind == FoldErrorKind::Overflow);
    CHECK(fold(bin(Op::Sub, U(K::U8, 0), U(K::U8, 1))).error.kind == FoldErrorKind::Overflow);
    CHECK(fold(bin(Op::Mul, I(K::I32, 65536), I(K::I32, 65536))).error.kind == FoldErrorKind::Overflow);
    CHECK(fold(bin(Op::Div, I(K::I8, -128), I(K::I8, -1))).error.kind == FoldErrorKind::Overflow);
    CHECK(fold(bin(Op::Div, I(K::I32, 1), I(K::I32, 0))).error.kind == FoldErrorKind::DivisionByZero);
    CHECK(fold(T::make<T::Unary>(Span{}, ty(K::I8), T::UnaryOp::Neg, I(K::I8, -128))).error.kind == FoldErrorKind::Overflow);
    CHECK(fold(T::make<T::Unary>(Span{}, ty(K::U8), T::UnaryOp::BitNot, U(K::U8, 0))).ok());
    CHECK(as_i64(fold(T::make<T::Unary>(Span{}, ty(K::U8), T::UnaryOp::BitNot, U(K::U8, 0)))) == 255);
    CHECK(as_i64(fold(T::make<T::Unary>(Span{}, ty(K::I8), T::UnaryOp::BitNot, I(K::I8, 0)))) == -1);
    // shifts
    CHECK(as_i64(fold(bin(Op::Shl, I(K::I32, 1), U(K::U32, 4)))) == 16);
    CHECK(fold(bin(Op::Shl, I(K::I32, 1), U(K::U32, 32))).error.kind == FoldErrorKind::ShiftCount);
    CHECK(as_i64(fold(bin(Op::Shr, I(K::I32, -8), U(K::U32, 1)))) == -4);
    // bit ops
    CHECK(as_i64(fold(bin(Op::BitAnd, I(K::I32, 12), I(K::I32, 10)))) == 8);
    CHECK(as_i64(fold(bin(Op::BitXor, I(K::I32, 12), I(K::I32, 10)))) == 6);
    // float arithmetic follows IEEE
    CHECK(as_f(fold(bin(Op::Add, F64(0.1), F64(0.2)))) == 0.1 + 0.2);
    CHECK(as_f(fold(bin(Op::Div, F64(1), F64(0)))) == INFINITY);
    CHECK(std::isnan(as_f(fold(bin(Op::Div, F64(0), F64(0))))));
    FoldResult nan = fold(bin(Op::Div, F64(0), F64(0)));
    CHECK(nan.value->as_float_bits() == kCanonicalNanF64);
    FoldResult nan32 = fold(bin(Op::Div, F32(0), F32(0)));
    CHECK(nan32.value->as_float_bits() == kCanonicalNanF32);
    // f32 arithmetic rounds to f32
    CHECK(as_f(fold(bin(Op::Add, F32(16777216.0), F32(1.0)))) == 16777216.0);
    CHECK(as_f(fold(bin(Op::Mul, F32(0.1), F32(3.0)))) == (double)(0.1f * 3.0f));
    // negation of float flips the sign bit, including for zero and NaN
    CHECK(std::signbit(as_f(fold(T::make<T::Unary>(Span{}, ty(K::F64), T::UnaryOp::Neg, F64(0.0))))));
    // comparisons
    CHECK(fold(cmp(Op::Lt, I(K::I32, 1), I(K::I32, 2))).value->as_bool());
    CHECK(!fold(cmp(Op::Eq, F64(NAN), F64(NAN))).value->as_bool());
    CHECK(fold(cmp(Op::Ne, F64(NAN), F64(NAN))).value->as_bool());
    CHECK(fold(cmp(Op::Eq, F64(0.0), F64(-0.0))).value->as_bool());
    CHECK(fold(cmp(Op::Ge, U(K::U64, ~0ull), U(K::U64, 1))).value->as_bool());
    CHECK(fold(cmp(Op::Lt, I(K::I64, -1), I(K::I64, 0))).value->as_bool());
    // short circuit: the untaken operand's error is never raised
    {
        auto bad = bin(Op::Div, I(K::I32, 1), I(K::I32, 0));
        auto bad_bool = cmp(Op::Eq, std::move(bad), I(K::I32, 0));
        auto r = fold(T::make<T::Logical>(Span{}, ty(K::Bool), T::LogicalOp::And, B(false), std::move(bad_bool)));
        CHECK(r.ok() && !r.value->as_bool());
        auto bad2 = cmp(Op::Eq, bin(Op::Div, I(K::I32, 1), I(K::I32, 0)), I(K::I32, 0));
        auto r2 = fold(T::make<T::Logical>(Span{}, ty(K::Bool), T::LogicalOp::Or, B(true), std::move(bad2)));
        CHECK(r2.ok() && r2.value->as_bool());
        auto bad3 = cmp(Op::Eq, bin(Op::Div, I(K::I32, 1), I(K::I32, 0)), I(K::I32, 0));
        auto r3 = fold(T::make<T::Logical>(Span{}, ty(K::Bool), T::LogicalOp::And, B(true), std::move(bad3)));
        CHECK(!r3.ok() && r3.error.kind == FoldErrorKind::DivisionByZero);
        // ?: evaluates only the selected arm
        auto c = fold(T::make<T::Cond>(Span{}, ty(K::I32), B(true), I(K::I32, 1), bin(Op::Div, I(K::I32, 1), I(K::I32, 0))));
        CHECK(c.ok() && as_i64(c) == 1);
        auto c2 = fold(T::make<T::Cond>(Span{}, ty(K::I32), B(false), I(K::I32, 1), bin(Op::Div, I(K::I32, 1), I(K::I32, 0))));
        CHECK(!c2.ok());
    }
    // conversions
    {
        auto widen = T::make<T::Convert>(Span{}, ty(K::I64), Conversion{ConversionKind::Widening}, I(K::I32, -5));
        CHECK(as_i64(fold(widen)) == -5 && fold(widen).value->type() == ty(K::I64));
        auto fw = T::make<T::Convert>(Span{}, ty(K::F64), Conversion{ConversionKind::Widening}, F32(0.5));
        CHECK(as_f(fold(fw)) == 0.5 && fold(fw).value->type() == ty(K::F64));
        auto fn = T::make<T::Convert>(Span{}, ty(K::F64), Conversion{ConversionKind::Widening},
                                      T::make<T::Const>(Span{}, ConstValue::of_float_bits(ty(K::F32), kCanonicalNanF32)));
        CHECK(fold(fn).value->as_float_bits() == kCanonicalNanF64);
    }
    // casts
    {
        auto c = T::make<T::Cast>(Span{}, ty(K::U8), ExplicitCast::Cast, I(K::I32, 300));
        CHECK(fold(c).error.kind == FoldErrorKind::CastFailed);
        auto t = T::make<T::Cast>(Span{}, ty(K::U8), ExplicitCast::Truncate, I(K::I32, 300));
        CHECK(as_i64(fold(t)) == 44);
        auto s = T::make<T::Cast>(Span{}, ty(K::U8), ExplicitCast::Saturate, I(K::I32, 300));
        CHECK(as_i64(fold(s)) == 255);
        auto bc = T::make<T::Cast>(Span{}, ty(K::U32), ExplicitCast::Bitcast, F32(1.0));
        CHECK(as_i64(fold(bc)) == 0x3f800000);
    }
    // non-constant forms
    {
        auto d = T::make<T::Deref>(Span{}, ty(K::I32), I(K::I32, 0));
        CHECK(fold(d).error.kind == FoldErrorKind::NotConstant);
    }
    std::printf(failures ? "%d FAILED\n" : "const folder ok\n", failures);
    return failures != 0;
}
