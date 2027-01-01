#pragma once

// semantic/analyser/const_eval.h
//
// Constant expressions: the checker that turns an AST expression into typed nodes
// (only the forms the draft allows), and the lazy evaluator that gives every
// constant its value.
//
//   AST --ConstChecker--> tast::Expr --ConstFolder--> ConstValue
//
// What is a constant expression (docs-draft, "Constant expressions"): literals and
// constants; unary, binary, `&&`, `||` and `?:` over constants; the cast family,
// `$sizeof`, `$alignof` and `$min/$max/$tiny/$epsilon` with constant operands;
// array and struct literals of constants. Calls, variables, statics, `$ref`,
// `$ptr`, dereference, field access and indexing are not constant (field access
// and indexing are not listed in the draft; TODO(OPEN) whether they should be).
//
// Constants are evaluated on demand, so one may be used before its declaration; a
// cycle is an error reported once, with the chain. A failed constant is Failed and
// stays silent afterwards, so one mistake gives one diagnostic.
//
// KNOWN LIMITATIONS
//   * Impl constants (`%T.$K`) get their type in collect_impls, which runs after
//     struct fields are resolved, so they cannot yet appear in a field's array
//     length (they work everywhere after that).
//   * `$sizeof(%S)` needs `%S` completed; inside a struct field's array length an
//     incomplete struct is reported as such. TODO: complete structs lazily.
//   * String literals are read without escapes (see string_literal_value).

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "semantic/analyser/const_folder.h"
#include "semantic/analyser/expr_checker.h"

namespace xenon::semantic {

class ConstEvaluator final : public ExprChecker {
public:
    explicit ConstEvaluator(AnalysisContext& ctx) : ExprChecker(ctx), folder_(ctx.registry, ctx.layout) {}


    // ---- entry points ------------------------------------------------------

    // The value of a module-level or impl constant, evaluating it first if needed.
    // nullopt if it failed (already reported, here or earlier).
    std::optional<ConstValue> value_of(ConstantSymbol& c) {
        switch (c.state) {
            case ConstState::Evaluated: return c.value;
            case ConstState::Failed: return std::nullopt;
            case ConstState::Evaluating: report_cycle(c); return std::nullopt;
            case ConstState::Unevaluated: break;
        }
        c.state = ConstState::Evaluating;
        stack_.push_back(&c);
        std::optional<ConstValue> v = evaluate_declared(c, c.type);
        stack_.pop_back();
        c.state = v ? ConstState::Evaluated : ConstState::Failed;
        c.value = v;
        return v;
    }

    // A static's initial value (an impl `static`), evaluated the same way.
    std::optional<ConstValue> initial_value_of(StaticSymbol& s) {
        if (s.state == ConstState::Evaluated) return s.initial_value;
        if (s.state != ConstState::Unevaluated) return std::nullopt;
        s.state = ConstState::Evaluating;
        std::optional<ConstValue> v = evaluate_declared(s, s.type);
        s.state = v ? ConstState::Evaluated : ConstState::Failed;
        s.initial_value = v;
        return v;
    }

    // An array length: a constant integer expression of at least 1.
    std::optional<uint64_t> array_length(const SourceUnit& unit, Scope& scope, const ast::Node& node) {
        std::optional<Checked> c = check(unit, scope, node);
        if (!c) return std::nullopt;
        const Type* type = c->type();
        if (is_error(type)) return std::nullopt;
        // An untyped literal length is usize; a typed one may be any integer type.
        const Type* target = c->is_pending() ? ctx_.registry.primitive(TypeKind::Usize) : type;
        if (!is_integer(target)) {
            ctx_.error(unit, node.span, "an array length must be an integer, not `" + to_string(type, true) + "`");
            return std::nullopt;
        }
        std::optional<ConstValue> v = fold_to(unit, std::move(*c), target, node.span);
        if (!v) return std::nullopt;
        const IntValue iv = v->as_integer();
        if (iv.negative || iv.magnitude == 0) {
            ctx_.error(unit, node.span, "an array length must be at least 1");
            return std::nullopt;
        }
        return iv.magnitude;
    }

    // Installs this evaluator as the array-length provider. The evaluator must
    // outlive every use of the hook.
    void install_array_length_hook() {
        ctx_.array_length_hook = [this](const SourceUnit& u, Scope& s, const ast::Node& n) { return array_length(u, s, n); };
    }
    // Checks and folds a standalone constant expression to `target`.
    std::optional<ConstValue> evaluate(const SourceUnit& unit, Scope& scope, const ast::Node& node, const Type* target) {
        std::optional<Checked> c = check(unit, scope, node);
        if (!c) return std::nullopt;
        return fold_to(unit, std::move(*c), target, node.span);
    }

protected:
    std::optional<ConstValue> constant_value(ConstantSymbol& c) override { return value_of(c); }

    std::optional<Checked> check_name(const SourceUnit& unit, Scope& scope, const ast::NameRef& ref) override {
        if (!ref.path) return std::nullopt;
        const std::vector<PathPart> parts = path_parts(unit, *ref.path);
        if (parts.empty()) return std::nullopt;
        const PathPart& last = parts.back();
        if (last.kind != ast::PathSegmentKind::CompileTimeName) {
            // A variable, function or module name. Nothing but constants is allowed.
            ctx_.error(unit, ref.span, "`" + std::string(last.name) + "` is not a constant; a constant expression may only name constants (`$NAME`)");
            return std::nullopt;
        }
        return constant_ref(unit, scope, ref);
    }

    std::optional<Checked> check_other(const SourceUnit& unit, Scope&, const ast::Node& node) override {
        switch (node.kind) {
            case ast::Kind::RefExpr: return not_constant(unit, node, "`$ref`");
            case ast::Kind::PtrExpr: return not_constant(unit, node, "`$ptr`");
            case ast::Kind::CallExpr: return not_constant_call(unit, static_cast<const ast::CallExpr&>(node));
            case ast::Kind::UnaryExpr: return not_constant(unit, node, "dereference");
            default: return not_constant(unit, node);
        }
    }

private:
    ConstFolder folder_;
    std::vector<ConstantSymbol*> stack_;


    std::optional<Checked> not_constant(const SourceUnit& unit, const ast::Node& node, const char* what = nullptr) {
        ctx_.error(unit, node.span, what ? std::string(what) + " is not allowed in a constant expression" : "not a constant expression");
        return std::nullopt;
    }

    // A call is never constant; an intrinsic call says which intrinsic it was.
    std::optional<Checked> not_constant_call(const SourceUnit& unit, const ast::CallExpr& call) {
        if (call.callee && call.callee->kind == ast::Kind::NameRef) {
            const auto& ref = static_cast<const ast::NameRef&>(*call.callee);
            if (ref.path) {
                const std::vector<PathPart> parts = path_parts(unit, *ref.path);
                if (parts.size() == 1 && parts[0].kind == ast::PathSegmentKind::CompileTimeName) {
                    if (const IntrinsicInfo* i = find_call_intrinsic(parts[0].name)) {
                        return not_constant(unit, call, ("`$" + std::string(i->name) + "`").c_str());
                    }
                }
            }
        }
        return not_constant(unit, call, "a call");
    }

    // ---- declared constants and statics -----------------------------------

    std::optional<ConstValue> evaluate_declared(const Symbol& symbol, const Type* type) {
        const DeclRef* ref = ctx_.declaration_of(symbol);
        if (!ref || !ref->node || ref->node->kind != ast::Kind::VarDecl) return std::nullopt;
        const auto& decl = static_cast<const ast::VarDecl&>(*ref->node);
        if (!decl.initializer || !type || is_error(type)) return std::nullopt;   // reported when declared
        Scope& scope = ctx_.file_scope(*symbol.module());
        std::optional<Checked> c = check(*ref->unit, scope, *decl.initializer);
        if (!c) return std::nullopt;
        return fold_to(*ref->unit, std::move(*c), type, decl.initializer->span);
    }

    void report_cycle(const ConstantSymbol& again) {
        std::string chain;
        bool started = false;
        for (const ConstantSymbol* c : stack_) {
            if (c == &again) started = true;
            if (started) chain += "$" + std::string(c->name.view()) + " -> ";
        }
        chain += "$" + std::string(again.name.view());
        const DeclRef* ref = ctx_.declaration_of(again);
        const SourceUnit* unit = ref ? ref->unit : nullptr;
        if (!unit) return;
        ctx_.error(*unit, again.span, "constant `$" + std::string(again.name.view()) + "` depends on itself: " + chain);
    }

    // Builds `value` at `target`, folds it, and checks the result's type.
    std::optional<ConstValue> fold_to(const SourceUnit& unit, Checked value, const Type* target, source::Span span) {
        const bool was_pending = value.is_pending();
        const Type* from = value.type();
        CoerceResult r = coerce(std::move(value), target);
        if (!r.ok()) {
            report_coerce(unit, r, from, target, span, was_pending);
            return std::nullopt;
        }
        if (!r.node) return std::nullopt;   // absorbed: the target was the Error type
        FoldResult f = folder_.fold(*r.node);
        if (!f.ok()) {
            report_fold(unit, f.error, span);
            return std::nullopt;
        }
        return std::move(f.value);
    }

    void report_fold(const SourceUnit& unit, const FoldError& e, source::Span fallback) {
        const source::Span at = e.span.end > e.span.start ? e.span : fallback;
        std::string msg;
        switch (e.kind) {
            case FoldErrorKind::None: return;
            case FoldErrorKind::NotConstant: msg = "not a constant expression"; break;
            case FoldErrorKind::Overflow: msg = "integer overflow in a constant expression"; break;
            case FoldErrorKind::DivisionByZero: msg = "division by zero in a constant expression"; break;
            case FoldErrorKind::ShiftCount: msg = "shift count is out of range for the operand type"; break;
            case FoldErrorKind::CastFailed: msg = "the value cannot be converted by this cast"; break;
            case FoldErrorKind::Malformed: msg = "malformed constant expression"; break;
        }
        if (!e.detail.empty()) msg += " (" + e.detail + ")";
        ctx_.error(unit, at, std::move(msg));
    }
};


// ---------------------------------------------------------------------------
// The pass
// ---------------------------------------------------------------------------

// Creates the evaluator and installs it as the array-length provider, so a
// struct field's `[$N]T` can evaluate `$N` while fields are being resolved. It
// runs before resolve_constants; the context keeps the evaluator alive.
inline void install_constant_evaluator(AnalysisContext& ctx) {
    auto evaluator = std::make_shared<ConstEvaluator>(ctx);
    evaluator->install_array_length_hook();
    ctx.const_evaluator = evaluator;
}

// Forces every constant and every impl static, so an unused one is still checked
// and its errors are reported. Module-level constants first (in declaration
// order), then each type's members.
inline void evaluate_constants(AnalysisContext& ctx) {
    if (!ctx.const_evaluator) install_constant_evaluator(ctx);
    auto& evaluator = *static_cast<ConstEvaluator*>(ctx.const_evaluator.get());
    for (const ConstWork& work : ctx.const_work) evaluator.value_of(*work.symbol);
    for (const TypeWork& work : ctx.type_work) {
        for (const Member* m : work.symbol->members()) {
            if (m->kind == Member::Kind::Constant) evaluator.value_of(*m->constant);
            else if (m->kind == Member::Kind::Static) evaluator.initial_value_of(*m->static_binding);
        }
    }
}

} // namespace xenon::semantic
