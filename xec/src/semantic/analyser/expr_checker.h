#pragma once

// semantic/analyser/expr_checker.h
//
// The part of expression checking that does not depend on where the expression
// appears: literals, unary and binary operators, `?:`, casts, `$sizeof`,
// `$alignof`, `$min` and friends, array and struct literals, and constant names.
//
// Two classes build on it:
//   * ConstEvaluator (const_eval.h): constant expressions. Names are constants,
//     everything else (calls, places, ...) is "not a constant expression".
//   * BodyChecker (body_checker.h): function bodies. Names also reach locals,
//     and calls, fields, indexing, references, pointers and volatile access exist.
//
// They differ only in the hooks below, so a body and a constant type an
// expression the same way.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "semantic/analyser/context.h"
#include "semantic/analyser/intrinsics.h"
#include "semantic/analyser/pending.h"
#include "semantic/analyser/type_resolver.h"

namespace xenon::semantic {

namespace detail {

// Decodes the body of a rune literal (`'a'`, `'\n'`, `'\x41'`, `'\u{1F600}'`).
// ASSUMPTION: the span covers the quotes.
inline std::optional<uint32_t> decode_rune(std::string_view text) {
    if (text.size() < 3 || text.front() != '\'' || text.back() != '\'') return std::nullopt;
    text = text.substr(1, text.size() - 2);
    if (text.empty()) return std::nullopt;
    if (text[0] != '\\') {
        // One UTF-8 sequence.
        const unsigned char c = static_cast<unsigned char>(text[0]);
        size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (n == 0 || text.size() != n) return std::nullopt;
        uint32_t cp = n == 1 ? c : c & (0xFF >> (n + 1));
        for (size_t i = 1; i < n; ++i) {
            const unsigned char cc = static_cast<unsigned char>(text[i]);
            if ((cc & 0xC0) != 0x80) return std::nullopt;
            cp = (cp << 6) | (cc & 0x3F);
        }
        return cp;
    }
    if (text.size() == 2) {
        switch (text[1]) {
            case 'n': return '\n';
            case 't': return '\t';
            case 'r': return '\r';
            case '0': return 0;
            case '\\': return '\\';
            case '\'': return '\'';
            case '"': return '"';
            default: return std::nullopt;
        }
    }
    auto hex = [](std::string_view h) -> std::optional<uint32_t> {
        if (h.empty() || h.size() > 8) return std::nullopt;
        uint32_t v = 0;
        for (char c : h) {
            uint32_t d;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else return std::nullopt;
            v = v * 16 + d;
        }
        return v;
    };
    if (text[1] == 'x') return text.size() == 4 ? hex(text.substr(2)) : std::nullopt;
    if (text[1] == 'u' && text.size() > 4 && text[2] == '{' && text.back() == '}') return hex(text.substr(3, text.size() - 4));
    return std::nullopt;
}

inline std::string clean_digits(std::string_view digits) {
    std::string out;
    for (char c : digits) {
        if (c != '_') out += c;
    }
    return out;
}

} // namespace detail

class ExprChecker {
public:
    explicit ExprChecker(AnalysisContext& ctx) : ctx_(ctx), resolver_(ctx) {
        env_.registry = &ctx.registry;
        env_.pointer_width = ctx.layout.target().pointer_width;
    }
    virtual ~ExprChecker() = default;
    ExprChecker(const ExprChecker&) = delete;
    ExprChecker& operator=(const ExprChecker&) = delete;

    // AST -> typed nodes. nullopt after reporting. `scope` is the file scope the
    // expression is written in; a body checker adds its local scopes on top.

    // ---- checking ----------------------------------------------------------

    // AST -> typed nodes for a constant expression. nullopt after reporting.
    std::optional<Checked> check(const SourceUnit& unit, Scope& scope, const ast::Node& node) {
        using K = ast::Kind;
        const TypeRegistry& reg = ctx_.registry;
        switch (node.kind) {
            case K::IntLit: return check_int(unit, static_cast<const ast::IntLit&>(node));
            case K::FloatLit: return check_float(unit, static_cast<const ast::FloatLit&>(node));
            case K::RuneLit: {
                const auto& r = static_cast<const ast::RuneLit&>(node);
                std::optional<uint32_t> cp = detail::decode_rune(text_of(unit, r.text));
                if (!cp || !is_unicode_scalar(*cp)) {
                    ctx_.error(unit, node.span, "invalid rune literal");
                    return std::nullopt;
                }
                return Checked::pending(rune_literal(env_, node.span, *cp));
            }
            case K::StrLit:
                return Checked::concrete(tast::make<tast::Const>(
                    node.span, ConstValue::of_str(reg.primitive(TypeKind::Str),
                                                  string_literal_value(text_of(unit, static_cast<const ast::StrLit&>(node).text)))));
            case K::BoolLit:
                return Checked::concrete(tast::make<tast::Const>(
                    node.span, ConstValue::of_bool(reg.primitive(TypeKind::Bool), static_cast<const ast::BoolLit&>(node).value)));
            case K::NullptrLit: return Checked::pending(nullptr_literal(env_, node.span));
            case K::ParenExpr: return check(unit, scope, *static_cast<const ast::ParenExpr&>(node).expression);
            case K::NameRef: return check_name(unit, scope, static_cast<const ast::NameRef&>(node));
            case K::UnaryExpr: return check_unary(unit, scope, static_cast<const ast::UnaryExpr&>(node));
            case K::BinaryExpr: return check_binary(unit, scope, static_cast<const ast::BinaryExpr&>(node));
            case K::CondExpr: return check_cond(unit, scope, static_cast<const ast::CondExpr&>(node));
            case K::CastExpr: return check_cast(unit, scope, static_cast<const ast::CastExpr&>(node));
            case K::SizeofExpr:
            case K::AlignofExpr: return size_or_align(unit, scope, node);
            case K::NumericLimitExpr: return numeric_limit(unit, scope, static_cast<const ast::NumericLimitExpr&>(node));
            case K::ArrayLit: return array_literal(unit, scope, static_cast<const ast::ArrayLit&>(node));
            case K::StructLit: return struct_literal(unit, scope, static_cast<const ast::StructLit&>(node));
            case K::ErrorExpr: return std::nullopt;   // the parser already complained
            default: return check_other(unit, scope, node);
        }
    }

protected:
    // ---- hooks -------------------------------------------------------------

    // A plain or qualified name in expression position.
    virtual std::optional<Checked> check_name(const SourceUnit& unit, Scope& scope, const ast::NameRef& ref) = 0;
    // Every kind this class does not handle: calls, `$ref`, `$ptr`, field access,
    // indexing, `*p`, `self`, ...
    virtual std::optional<Checked> check_other(const SourceUnit& unit, Scope& scope, const ast::Node& node) = 0;
    // The value of a constant, evaluating it first if needed.
    virtual std::optional<ConstValue> constant_value(ConstantSymbol& c) = 0;

    // ---- state -------------------------------------------------------------

    using Op = tast::BinaryOp;
    using Expr = tast::ExprPtr;

    AnalysisContext& ctx_;
    TypeResolver resolver_;
    LiteralEnv env_;


    const TypeRegistry& reg() const { return ctx_.registry; }
    const Type* prim(TypeKind k) const { return ctx_.registry.primitive(k); }

    static std::string ty(const Type* t) { return to_string(t, /*qualify_structs=*/true); }

    // A reference operand is read before an operator applies to it.
    Checked read_value(Checked value) {
        if (value.is_pending()) return value;
        const RefType* r = as_ref(value.type());
        if (!r) return value;
        const source::Span span = value.span();
        return Checked::concrete(tast::make<tast::ReadRef>(span, r->pointee(), value.take_node()));
    }

    std::optional<Checked> unsupported(const SourceUnit& unit, const ast::Node& node, const std::string& what) {
        ctx_.error(unit, node.span, what);
        return std::nullopt;
    }


    void report_coerce(const SourceUnit& unit, const CoerceResult& r, const Type* from, const Type* target, source::Span span,
                       bool pending) {
        if (r.error == CoerceError::NoConversion) {
            ctx_.error(unit, span, "expected `" + ty(target) + "`, found `" + ty(from) + "`");
            return;
        }
        report_build(unit, r.build_error, from, target, span, pending);
    }

    void report_build(const SourceUnit& unit, const BuildError& e, const Type* from, const Type* target, source::Span span, bool) {
        const source::Span at = e.span.end > e.span.start ? e.span : span;
        switch (e.kind) {
            case BuildErrorKind::None: return;
            case BuildErrorKind::NotAccepted:
                ctx_.error(unit, at, "a " + (from ? ty(from) : std::string("literal")) + " cannot be used as `" + ty(target) + "`");
                return;
            case BuildErrorKind::OutOfRange: ctx_.error(unit, at, "the value does not fit in `" + ty(target) + "`"); return;
            case BuildErrorKind::InexactFloat:
                ctx_.error(unit, at, "the integer is not exactly representable as `" + ty(target) + "`");
                return;
            case BuildErrorKind::FloatOutOfRange: ctx_.error(unit, at, "the value is out of range for `" + ty(target) + "`"); return;
            case BuildErrorKind::FloatUnderflow:
                ctx_.error(unit, at, "the non-zero value rounds to zero in `" + ty(target) + "`");
                return;
            case BuildErrorKind::InvalidOperation:
                ctx_.error(unit, at, "this operator is not defined for `" + ty(target) + "`");
                return;
            case BuildErrorKind::NoDefault: ctx_.error(unit, at, "`nullptr` needs a pointer type from its context"); return;
        }
    }

    // A concrete-typed, folded-later node out of a Checked, using the default type
    // for a pending value (operand of a cast, element of an array, ...).
    std::optional<Expr> concrete(const SourceUnit& unit, Checked value, source::Span span) {
        const bool pending = value.is_pending();
        const Type* from = value.type();
        CoerceResult r = finalize_default(std::move(value), reg());
        if (!r.ok()) {
            if (r.error == CoerceError::Build) report_build(unit, r.build_error, from, from, span, pending);
            return std::nullopt;
        }
        if (!r.node) return std::nullopt;
        return std::move(r.node);
    }

    std::optional<Expr> coerced(const SourceUnit& unit, Checked value, const Type* target, source::Span span) {
        const bool pending = value.is_pending();
        const Type* from = value.type();
        CoerceResult r = coerce(std::move(value), target);
        if (!r.ok()) {
            report_coerce(unit, r, from, target, span, pending);
            return std::nullopt;
        }
        if (!r.node) return std::nullopt;
        return std::move(r.node);
    }

    // ---- literals ----------------------------------------------------------

    const Type* suffix_type(const SourceUnit& unit, const std::optional<source::Span>& suffix, source::Span whole) {
        const std::string_view text = text_of(unit, *suffix);
        const Type* t = reg().find_primitive(text);
        if (!t) ctx_.error(unit, suffix->start < suffix->end ? *suffix : whole, "unknown literal suffix `" + std::string(text) + "`");
        return t;
    }

    std::optional<Checked> check_int(const SourceUnit& unit, const ast::IntLit& lit) {
        const std::optional<uint64_t> magnitude = parse_int_digits(text_of(unit, lit.digits), lit.base);
        if (!magnitude) {
            ctx_.error(unit, lit.span, "integer literal is too large (it does not fit in 64 bits)");
            return std::nullopt;
        }
        const IntValue value = IntValue::from_u64(*magnitude);
        Pending p = int_literal(env_, lit.span, value);
        if (lit.unsuffixed || !lit.suffix) return Checked::pending(std::move(p));
        const Type* t = suffix_type(unit, lit.suffix, lit.span);
        if (!t) return std::nullopt;
        return built_at(unit, p, t, lit.span);
    }

    std::optional<Checked> check_float(const SourceUnit& unit, const ast::FloatLit& lit) {
        if (lit.base != ast::NumericBase::Decimal) {
            ctx_.error(unit, lit.span, "only decimal float literals are supported");   // TODO(OPEN): hex floats
            return std::nullopt;
        }
        Pending p = float_literal(env_, lit.span, detail::clean_digits(text_of(unit, lit.digits)));
        if (lit.unsuffixed || !lit.suffix) return Checked::pending(std::move(p));
        const Type* t = suffix_type(unit, lit.suffix, lit.span);
        if (!t) return std::nullopt;
        return built_at(unit, p, t, lit.span);
    }

    std::optional<Checked> built_at(const SourceUnit& unit, const Pending& p, const Type* t, source::Span span) {
        if (!p.can_become(t)) {
            ctx_.error(unit, span, "this literal cannot have type `" + ty(t) + "`");
            return std::nullopt;
        }
        BuildResult r = p.build(t);
        if (!r.error.ok()) {
            report_build(unit, r.error, p.provisional, t, span, true);
            return std::nullopt;
        }
        if (!r.node) return std::nullopt;
        return Checked::concrete(std::move(r.node));
    }
    // `$NAME`, `mod.$NAME`, `%T.$NAME`, `mod.%T.$NAME` as a value.
    std::optional<Checked> constant_ref(const SourceUnit& unit, Scope& scope, const ast::NameRef& ref) {
        const std::vector<PathPart> parts = path_parts(unit, *ref.path);
        ConstantSymbol* symbol = find_constant(unit, scope, parts);
        if (!symbol || !symbol->type) return std::nullopt;
        std::optional<ConstValue> v = constant_value(*symbol);
        if (!v) return std::nullopt;
        return Checked::concrete(tast::make<tast::Const>(ref.span, std::move(*v)));
    }


    // `$K`, `mod.$K`, `%T.$K`, `mod.%T.$K`.
    ConstantSymbol* find_constant(const SourceUnit& unit, Scope& scope, const std::vector<PathPart>& parts) {
        const PathPart& last = parts.back();
        const ModuleSymbol* from = scope.module();
        const Name name = ctx_.symbols.find_name(last.name);
        const bool compile_time = last.kind == ast::PathSegmentKind::CompileTimeName;
        const Sigil sigil = compile_time ? Sigil::Constant : Sigil::None;
        const std::string written = (compile_time ? "$" : "") + std::string(last.name);

        if (parts.size() == 1) {
            Scope::Found found = name ? scope.lookup(name, sigil) : Scope::Found{};
            if (!found || found.entry->symbol->kind != SymbolKind::Constant) {
                ctx_.error(unit, last.span, "unknown constant `" + written + "`");
                return nullptr;
            }
            return static_cast<ConstantSymbol*>(found.entry->symbol);
        }

        // `%T.$K` or `mod.%T.$K`: the segment before the constant is a type.
        if (parts[parts.size() - 2].kind == ast::PathSegmentKind::TypeName) {
            const std::vector<PathPart> type_parts(parts.begin(), parts.end() - 1);
            TypeSymbol* type = resolver_.resolve_type_parts(unit, scope, type_parts);
            if (!type) return nullptr;
            const Member* m = name ? type->find_member(name) : nullptr;
            if (!m || m->kind != Member::Kind::Constant) {
                ctx_.error(unit, last.span, "type `%" + std::string(type->name.view()) + "` has no constant `" + written + "`");
                return nullptr;
            }
            if (!type->member_visible_from(*m, nullptr, *from)) {
                ctx_.error(unit, last.span, "constant `" + written + "` is private", {ctx_.note_at(*m->constant, "declared here")});
                return nullptr;
            }
            return m->constant;
        }

        // `mod.$K`
        const ModuleSymbol* target = resolver_.resolve_module_path(unit, *from, parts, parts.size() - 1);
        if (!target) return nullptr;
        const ScopeEntry* entry = name ? ctx_.scopes.file(*target).find_local(name, sigil) : nullptr;
        if (!entry || entry->symbol->kind != SymbolKind::Constant) {
            ctx_.error(unit, last.span, "module `" + target->path + "` has no constant `" + written + "`");
            return nullptr;
        }
        auto* constant = static_cast<ConstantSymbol*>(entry->symbol);
        if (!constant->visible_from(*from)) {
            ctx_.error(unit, last.span, "constant `" + written + "` is private to module `" + target->path + "`",
                       {ctx_.note_at(*constant, "declared here")});
            return nullptr;
        }
        resolver_.mark_import_used(*from, *target);
        return constant;
    }

    // ---- operators ---------------------------------------------------------

    std::optional<Checked> check_unary(const SourceUnit& unit, Scope& scope, const ast::UnaryExpr& e) {
        if (e.op == ast::UnaryOp::Dereference) return check_other(unit, scope, e);
        std::optional<Checked> operand = check(unit, scope, *e.operand);
        if (!operand) return std::nullopt;
        *operand = read_value(std::move(*operand));
        const source::Span span = e.span;
        if (operand->is_pending()) {
            const Pending& p = operand->pending_value();
            std::optional<Pending> r;
            if (e.op == ast::UnaryOp::Negate) r = negate(env_, p, span);
            else if (e.op == ast::UnaryOp::BitwiseNot) r = bit_not(p, span);
            if (r) return Checked::pending(std::move(*r));
            ctx_.error(unit, span, "this operator cannot be applied to " + ty(p.provisional));
            return std::nullopt;
        }
        const Type* t = operand->type();
        tast::UnaryOp op = tast::UnaryOp::Neg;
        bool ok = false;
        switch (e.op) {
            case ast::UnaryOp::Negate: op = tast::UnaryOp::Neg; ok = is_signed_integer(t->kind) || is_float(t); break;
            case ast::UnaryOp::BitwiseNot: op = tast::UnaryOp::BitNot; ok = is_integer(t); break;
            case ast::UnaryOp::LogicalNot: op = tast::UnaryOp::Not; ok = t->kind == TypeKind::Bool; break;
            default: break;
        }
        if (!ok) {
            ctx_.error(unit, span, "this operator cannot be applied to `" + ty(t) + "`");
            return std::nullopt;
        }
        return Checked::concrete(tast::make<tast::Unary>(span, t, op, operand->take_node()));
    }

    static std::optional<Op> arithmetic_op(ast::BinaryOp op) {
        switch (op) {
            case ast::BinaryOp::Add: return Op::Add;
            case ast::BinaryOp::Subtract: return Op::Sub;
            case ast::BinaryOp::Multiply: return Op::Mul;
            case ast::BinaryOp::Divide: return Op::Div;
            case ast::BinaryOp::ShiftLeft: return Op::Shl;
            case ast::BinaryOp::ShiftRight: return Op::Shr;
            case ast::BinaryOp::BitwiseAnd: return Op::BitAnd;
            case ast::BinaryOp::BitwiseOr: return Op::BitOr;
            case ast::BinaryOp::BitwiseXor: return Op::BitXor;
            case ast::BinaryOp::Equal: return Op::Eq;
            case ast::BinaryOp::NotEqual: return Op::Ne;
            case ast::BinaryOp::Less: return Op::Lt;
            case ast::BinaryOp::LessEqual: return Op::Le;
            case ast::BinaryOp::Greater: return Op::Gt;
            case ast::BinaryOp::GreaterEqual: return Op::Ge;
            default: return std::nullopt;
        }
    }

    std::optional<Checked> check_binary(const SourceUnit& unit, Scope& scope, const ast::BinaryExpr& e) {
        std::optional<Checked> l = check(unit, scope, *e.left);
        std::optional<Checked> r = check(unit, scope, *e.right);   // check both, so both are reported
        if (!l || !r) return std::nullopt;
        *l = read_value(std::move(*l));
        *r = read_value(std::move(*r));
        const source::Span span = e.span;

        if (e.op == ast::BinaryOp::LogicalAnd || e.op == ast::BinaryOp::LogicalOr) {
            const Type* b = prim(TypeKind::Bool);
            std::optional<Expr> a = coerced(unit, std::move(*l), b, e.left->span);
            std::optional<Expr> c = coerced(unit, std::move(*r), b, e.right->span);
            if (!a || !c) return std::nullopt;
            const tast::LogicalOp op = e.op == ast::BinaryOp::LogicalAnd ? tast::LogicalOp::And : tast::LogicalOp::Or;
            return Checked::concrete(tast::make<tast::Logical>(span, b, op, std::move(*a), std::move(*c)));
        }

        const std::optional<Op> op = arithmetic_op(e.op);
        if (!op) return unsupported(unit, e, "this operator does not exist");
        if (*op == Op::Shl || *op == Op::Shr) return shift(unit, *op, std::move(*l), std::move(*r), span, e);
        return arith_or_compare(unit, *op, std::move(*l), std::move(*r), span, e);
    }

    // `a << n`, `a >> n`: the count may have any integer type and the operands
    // do not need a common type; the result has the left operand's type.
    std::optional<Checked> shift(const SourceUnit& unit, Op op, Checked l, Checked r, source::Span span, const ast::BinaryExpr& e) {
        const char* symbol = op == Op::Shl ? "`<<`" : "`>>`";
        if (l.is_pending() && r.is_pending()) {
            std::optional<Pending> p = ::xenon::semantic::shift(env_, op, l.pending_value(), r.pending_value(), span);
            if (!p) {
                ctx_.error(unit, span, std::string("the operands of ") + symbol + " cannot be literals of these kinds");
                return std::nullopt;
            }
            return Checked::pending(std::move(*p));
        }
        if (l.is_pending()) {
            std::optional<Expr> count = concrete(unit, std::move(r), e.right->span);
            if (!count) return std::nullopt;
            const Pending left = l.pending_value();
            std::optional<Pending> p = with_concrete_rhs(env_, op, left, std::move(*count), span);
            if (!p) {
                ctx_.error(unit, span, std::string("invalid operands for ") + symbol);
                return std::nullopt;
            }
            return Checked::pending(std::move(*p));
        }
        const Type* lt = l.type();
        if (!is_integer(lt)) {
            ctx_.error(unit, span, std::string(symbol) + " cannot be applied to `" + ty(lt) + "`");
            return std::nullopt;
        }
        std::optional<Expr> rhs = concrete(unit, std::move(r), e.right->span);   // an untyped count is an i32
        if (!rhs) return std::nullopt;
        if (!is_integer((*rhs)->type)) {
            ctx_.error(unit, e.right->span, std::string("the right operand of ") + symbol + " must be an integer, not `" + ty((*rhs)->type) + "`");
            return std::nullopt;
        }
        return Checked::concrete(tast::make<tast::Binary>(span, lt, op, l.take_node(), std::move(*rhs)));
    }

    virtual std::optional<Checked> arith_or_compare(const SourceUnit& unit, Op op, Checked l, Checked r, source::Span span,
                                            const ast::BinaryExpr& e) {
        const bool compare = tast::is_comparison(op);
        const Type* bool_type = prim(TypeKind::Bool);

        if (l.is_pending() && r.is_pending() && !compare) {
            std::optional<Pending> p = arith(env_, op, l.pending_value(), r.pending_value(), span);
            if (!p) {
                ctx_.error(unit, span, "these literals cannot be combined: " + ty(l.type()) + " and " + ty(r.type()));
                return std::nullopt;
            }
            return Checked::pending(std::move(*p));
        }

        // Operand type: both pending (a comparison) -> the unified literal type's
        // default; one concrete -> that type; both concrete -> must agree.
        const Type* t = nullptr;
        if (l.is_pending() && r.is_pending()) {
            const Type* unified = unify_literal_types(reg(), l.type(), r.type());
            if (!unified) {
                ctx_.error(unit, span, "cannot compare " + ty(l.type()) + " with " + ty(r.type()));
                return std::nullopt;
            }
            t = default_literal_type(reg(), unified);
        } else if (l.is_pending()) {
            t = r.type();
        } else if (r.is_pending()) {
            t = l.type();
        } else {
            t = common_type(ctx_.registry, l.type(), r.type());
            if (!t) {
                ctx_.error(unit, span, "no common type for `" + ty(l.type()) + "` and `" + ty(r.type()) + "`; mixed signedness and integer/float mixes need an explicit cast");
                return std::nullopt;
            }
        }
        // A reference operand is read before the operator applies.
        if (const RefType* rt = as_ref(t)) t = rt->pointee();

        if (is_error(t)) return std::nullopt;
        if (!operator_applies(op, t)) {
            ctx_.error(unit, span, "this operator cannot be applied to `" + ty(t) + "`");
            return std::nullopt;
        }
        std::optional<Expr> a = coerced(unit, std::move(l), t, e.left->span);
        std::optional<Expr> b = coerced(unit, std::move(r), t, e.right->span);
        if (!a || !b) return std::nullopt;
        return Checked::concrete(tast::make<tast::Binary>(span, compare ? bool_type : t, op, std::move(*a), std::move(*b)));
    }

    static bool operator_applies(Op op, const Type* t) {
        switch (op) {
            case Op::Eq:
            case Op::Ne:
                return is_integer(t) || is_float(t) || t->kind == TypeKind::Bool || t->kind == TypeKind::Char ||
                       t->kind == TypeKind::Rune || t->kind == TypeKind::Str || t->kind == TypeKind::Ptr;
            case Op::Lt:
            case Op::Le:
            case Op::Gt:
            case Op::Ge:
                return is_integer(t) || is_float(t) || t->kind == TypeKind::Char || t->kind == TypeKind::Rune;
            default: return detail::op_allowed(op, t);
        }
    }

    std::optional<Checked> check_cond(const SourceUnit& unit, Scope& scope, const ast::CondExpr& e) {
        std::optional<Checked> c = check(unit, scope, *e.condition);
        std::optional<Checked> a = check(unit, scope, *e.then_expr);
        std::optional<Checked> b = check(unit, scope, *e.else_expr);
        if (!c || !a || !b) return std::nullopt;
        std::optional<Expr> cond = coerced(unit, std::move(*c), prim(TypeKind::Bool), e.condition->span);
        if (!cond) return std::nullopt;
        if (a->is_pending() && b->is_pending()) {
            std::optional<Pending> p = conditional(env_, std::move(*cond), a->pending_value(), b->pending_value(), e.span);
            if (!p) {
                ctx_.error(unit, e.span, "the branches have incompatible literal types " + ty(a->type()) + " and " + ty(b->type()));
                return std::nullopt;
            }
            return Checked::pending(std::move(*p));
        }
        const Type* t = a->is_pending() ? b->type() : b->is_pending() ? a->type() : common_type(ctx_.registry, a->type(), b->type());
        if (!t) {
            ctx_.error(unit, e.span, "the branches have no common type: `" + ty(a->type()) + "` and `" + ty(b->type()) + "`");
            return std::nullopt;
        }
        std::optional<Expr> x = coerced(unit, std::move(*a), t, e.then_expr->span);
        std::optional<Expr> y = coerced(unit, std::move(*b), t, e.else_expr->span);
        if (!x || !y) return std::nullopt;
        return Checked::concrete(tast::make<tast::Cond>(e.span, t, std::move(*cond), std::move(*x), std::move(*y)));
    }

    // ---- casts, sizes, limits ---------------------------------------------

    std::optional<Checked> check_cast(const SourceUnit& unit, Scope& scope, const ast::CastExpr& e) {
        const Type* target = resolver_.resolve(unit, scope, e.type.get());
        std::optional<Checked> operand = check(unit, scope, *e.expression);
        if (!operand || is_error(target)) return std::nullopt;
        std::optional<Expr> node = concrete(unit, std::move(*operand), e.expression->span);
        if (!node) return std::nullopt;
        ExplicitCast kind = ExplicitCast::Cast;
        switch (e.cast) {
            case ast::CastKind::Cast: kind = ExplicitCast::Cast; break;
            case ast::CastKind::Bitcast: kind = ExplicitCast::Bitcast; break;
            case ast::CastKind::Saturate: kind = ExplicitCast::Saturate; break;
            case ast::CastKind::Truncate: kind = ExplicitCast::Truncate; break;
        }
        const Type* from = (*node)->type;
        if (from == target) return Checked::concrete(std::move(*node));   // casting to the same type
        if (!is_cast_allowed(kind, from, target)) {
            ctx_.error(unit, e.span, "no such cast from `" + ty(from) + "` to `" + ty(target) + "`");
            return std::nullopt;
        }
        return Checked::concrete(tast::make<tast::Cast>(e.span, target, kind, std::move(*node)));
    }

    std::optional<Checked> size_or_align(const SourceUnit& unit, Scope& scope, const ast::Node& node) {
        const bool is_size = node.kind == ast::Kind::SizeofExpr;
        const ast::Node* written = is_size ? static_cast<const ast::SizeofExpr&>(node).type.get()
                                           : static_cast<const ast::AlignofExpr&>(node).type.get();
        const Type* t = resolver_.resolve(unit, scope, written);
        if (is_error(t)) return std::nullopt;
        const SizeOrAlign r = size_or_align_value(is_size ? Intrinsic::Sizeof : Intrinsic::Alignof, ctx_.layout, ctx_.registry, t);
        if (!r.value) {
            ctx_.error(unit, node.span, "`" + ty(t) + "` has no size here" +
                                            (r.failure == LayoutFailure::Unsized ? " (it is unsized or not yet complete)" : ""));
            return std::nullopt;
        }
        return Checked::concrete(tast::make<tast::Const>(node.span, *r.value));
    }

    std::optional<Checked> numeric_limit(const SourceUnit& unit, Scope& scope, const ast::NumericLimitExpr& e) {
        const Type* t = resolver_.resolve(unit, scope, e.type.get());
        if (is_error(t)) return std::nullopt;
        using L = ast::NumericLimitKind;
        const Intrinsic id = e.limit == L::Min ? Intrinsic::Min : e.limit == L::Max ? Intrinsic::Max
                           : e.limit == L::Tiny ? Intrinsic::Tiny : Intrinsic::Epsilon;
        std::optional<ConstValue> v = limit_value(id, t, ctx_.layout.target().pointer_width);
        if (!v) {
            ctx_.error(unit, e.span, "`$" + std::string(info_of(id).name) + "` is not defined for `" + ty(t) + "`");
            return std::nullopt;
        }
        return Checked::concrete(tast::make<tast::Const>(e.span, std::move(*v)));
    }

    // ---- aggregates --------------------------------------------------------

    std::optional<Checked> array_literal(const SourceUnit& unit, Scope& scope, const ast::ArrayLit& e) {
        if (e.elements.empty()) {
            ctx_.error(unit, e.span, "an array literal needs at least one element (an array has length of at least 1)");
            return std::nullopt;
        }
        const Type* element = e.explicit_type ? resolver_.resolve(unit, scope, e.explicit_type.get()) : nullptr;
        if (element && is_error(element)) return std::nullopt;
        std::vector<Expr> nodes;
        bool ok = true;
        for (const ast::ExpressionPtr& item : e.elements) {
            std::optional<Checked> c = check(unit, scope, *item);
            if (!c) { ok = false; continue; }
            std::optional<Expr> n;
            if (!element) {
                n = concrete(unit, std::move(*c), item->span);   // the first element fixes the type
                if (n) element = (*n)->type;
            } else {
                n = coerced(unit, std::move(*c), element, item->span);
            }
            if (!n) { ok = false; continue; }
            nodes.push_back(std::move(*n));
        }
        if (!ok || !element) return std::nullopt;
        return Checked::concrete(tast::make<tast::ArrayLit>(e.span, ctx_.registry.array(nodes.size(), element), std::move(nodes)));
    }

    std::optional<Checked> struct_literal(const SourceUnit& unit, Scope& scope, const ast::StructLit& e) {
        if (!e.type_path) return std::nullopt;
        TypeSymbol* symbol = resolver_.resolve_type_path(unit, scope, *e.type_path);
        if (!symbol) return std::nullopt;
        const StructType* st = symbol->type;
        if (!st->is_complete()) {
            ctx_.error(unit, e.span, "`%" + std::string(symbol->name.view()) + "` is not complete here");
            return std::nullopt;
        }
        const auto& fields = st->fields();
        std::vector<Expr> slots(fields.size());
        std::vector<bool> given(fields.size(), false);
        bool ok = true;
        size_t position = 0;
        for (const ast::FieldInit& init : e.fields) {
            size_t index = fields.size();
            // ASSUMPTION: an empty name span is a positional initializer.
            if (init.name.start == init.name.end) {
                index = position++;
            } else {
                const std::string_view n = text_of(unit, init.name);
                for (size_t i = 0; i < fields.size(); ++i) {
                    if (fields[i].name == n) index = i;
                }
                if (index == fields.size()) {
                    ctx_.error(unit, init.name, "`%" + std::string(symbol->name.view()) + "` has no field `" + std::string(n) + "`");
                    ok = false;
                    continue;
                }
            }
            if (index >= fields.size()) {
                ctx_.error(unit, e.span, "too many initializers for `%" + std::string(symbol->name.view()) + "`");
                ok = false;
                break;
            }
            if (given[index]) {
                ctx_.error(unit, init.name, "field `" + fields[index].name + "` is initialised twice");
                ok = false;
                continue;
            }
            given[index] = true;
            if (!init.value) { ok = false; continue; }
            std::optional<Checked> c = check(unit, scope, *init.value);
            if (!c) { ok = false; continue; }
            std::optional<Expr> n = coerced(unit, std::move(*c), fields[index].type, init.value->span);
            if (!n) { ok = false; continue; }
            slots[index] = std::move(*n);
        }
        for (size_t i = 0; i < fields.size() && ok; ++i) {
            if (!given[i]) {
                ctx_.error(unit, e.span, "missing field `" + fields[i].name + "` in `%" + std::string(symbol->name.view()) + "`");
                ok = false;
            }
        }
        if (!ok) return std::nullopt;
        return Checked::concrete(tast::make<tast::StructLit>(e.span, st, std::move(slots)));
    }
};

} // namespace xenon::semantic
