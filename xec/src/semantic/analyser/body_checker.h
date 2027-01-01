#pragma once

// semantic/analyser/body_checker.h
//
// Function bodies: statements, locals, calls, places and everything else that
// needs a function around it. It produces tast::Function bodies and fills
// ctx.program.
//
//   create_function_shells   one tast::Function per FunctionSymbol (parameters
//                            become its first locals), so calls can point at a
//                            function whose body is not built yet
//   check_bodies             checks every body, then lets unused-import
//                            reporting run (ctx.import_use_complete)
//
// What it checks (draft: Expressions, Statements, Bindings, Memory):
//   * types of every expression, with implicit conversions made explicit
//   * places and mutability; `$ref`/`$ptr`; assignment targets
//   * `unsafe`: raw dereference and indexing, volatile access, extern calls
//   * overload resolution, receiver tiers for methods
//   * returns, termination, unreachable code
//   * definite assignment of bindings
//
// The operators, literals, casts and aggregates are shared with constant
// expressions (expr_checker.h).
//
// KNOWN GAPS (TODO): `unsafe func` (the AST has no flag for it), the range `do`
// statement (the draft gives it no semantics), the aliasing check on `&mut`
// arguments, a constant shift count / pointer-alignment compile error, `required
// functions` (`main`).

#include <algorithm>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "semantic/analyser/passes/declarations.h"
#include "semantic/analyser/const_eval.h"
#include "semantic/analyser/expr_checker.h"
#include "semantic/analyser/intrinsics.h"

namespace xenon::semantic {

// ---------------------------------------------------------------------------
// Function shells
// ---------------------------------------------------------------------------

inline void create_function_shells(AnalysisContext& ctx) {
    // One Global per impl `static`, with the value evaluate_constants computed.
    for (const TypeWork& work : ctx.type_work) {
        for (const Member* m : work.symbol->members()) {
            if (m->kind != Member::Kind::Static || !m->static_binding->type || is_error(m->static_binding->type)) continue;
            const StaticSymbol& st = *m->static_binding;
            auto g = std::make_unique<tast::Global>();
            g->name = (st.module() && !st.module()->path.empty() ? st.module()->path + "." : std::string()) + "%" +
                      std::string(work.symbol->name.view()) + "." + std::string(st.name.view());
            g->type = st.type;
            g->is_mutable = st.is_mut;
            g->initial = st.initial_value;
            g->span = st.span;
            ctx.tast_globals[&st] = ctx.program.add_global(std::move(g));
        }
    }
    for (FunctionSymbol* symbol : ctx.functions) {
        auto fn = std::make_unique<tast::Function>();
        const ModuleSymbol* module = symbol->module();
        fn->module = module ? module->path : std::string();
        fn->owner = symbol->owner_type ? static_cast<const Type*>(symbol->owner_type->type) : nullptr;
        fn->name = std::string(symbol->name.view());
        fn->receiver = symbol->signature.receiver;
        fn->return_type = symbol->return_type ? symbol->return_type : ctx.registry.void_type();
        fn->is_pub = symbol->is_pub;
        fn->is_extern = symbol->is_extern;
        fn->extern_symbol = symbol->is_extern ? symbol->link_symbol() : std::string();
        fn->is_noreturn = symbol->attributes.noreturn;
        fn->span = symbol->span;
        if (symbol->is_method() && fn->owner) {
            const Type* self_type = fn->owner;
            if (symbol->signature.receiver == ReceiverForm::Ref) self_type = ctx.registry.ref(false, self_type);
            if (symbol->signature.receiver == ReceiverForm::RefMut) self_type = ctx.registry.ref(true, self_type);
            fn->add_local("self", self_type, symbol->receiver_is_mut, true, symbol->span);
        }
        for (const Parameter& p : symbol->parameters) {
            fn->add_local(p.name ? std::string(p.name.view()) : std::string("_"), p.type, p.is_mut, true, p.span);
        }
        ctx.tast_functions[symbol] = ctx.program.add_function(std::move(fn));
    }
}

// ---------------------------------------------------------------------------
// The checker
// ---------------------------------------------------------------------------

class BodyChecker final : public ExprChecker {
public:
    BodyChecker(AnalysisContext& ctx, ConstEvaluator& consts) : ExprChecker(ctx), consts_(consts) {}

    void check_function(FunctionSymbol& symbol) {
        const DeclRef* decl = ctx_.declaration_of(symbol);
        if (!decl || !decl->node) return;
        const ast::Block* body = nullptr;
        if (decl->node->kind == ast::Kind::FuncDecl) body = static_cast<const ast::FuncDecl&>(*decl->node).body.get();
        else if (decl->node->kind == ast::Kind::MethodDecl) body = static_cast<const ast::MethodDecl&>(*decl->node).body.get();
        if (!body || symbol.is_extern) return;

        begin_function(symbol, *decl->unit);
        bool terminates = false;
        tast::BlockPtr block = check_block_in(*body, *scopes_.back(), /*is_unsafe=*/false, &terminates);

        if (fn_->is_noreturn) {
            if (!terminates) ctx_.error(*unit_, symbol.span, "a `$[noreturn]` function must not return: its body has to terminate (loop forever or call a `$[noreturn]` function)");
        } else if (!is_void(fn_->return_type) && !is_error(fn_->return_type) && !terminates) {
            ctx_.error(*unit_, symbol.span, "function `" + std::string(symbol.name.view()) + "` does not return a value on every path");
        }
        fn_->set_body(std::move(block));
        end_function();
    }

protected:
    // ---- ExprChecker hooks -------------------------------------------------

    std::optional<ConstValue> constant_value(ConstantSymbol& c) override { return consts_.value_of(c); }

    std::optional<Checked> check_name(const SourceUnit& unit, Scope& scope, const ast::NameRef& ref) override;
    std::optional<Checked> check_other(const SourceUnit& unit, Scope& scope, const ast::Node& node) override;
    std::optional<Checked> arith_or_compare(const SourceUnit& unit, Op op, Checked l, Checked r, source::Span span,
                                            const ast::BinaryExpr& e) override;

private:
    // ---- per-function state ------------------------------------------------

    struct LoopInfo {
        std::vector<std::vector<char>> breaks;      // `assigned_` at each break
        std::vector<std::vector<char>> continues;   // ... and at each continue
    };

    ConstEvaluator& consts_;
    tast::Function* fn_ = nullptr;
    const FunctionSymbol* symbol_ = nullptr;
    const SourceUnit* unit_ = nullptr;
    std::vector<std::unique_ptr<Scope>> scopes_;      // block scopes, innermost last
    std::unordered_map<const LocalSymbol*, tast::Local*> locals_;
    std::vector<char> assigned_;                      // by Local::id: definitely assigned
    bool unreachable_ = false;                        // every binding counts as assigned
    bool no_read_ = false;                            // checking the target of `x = e`
    int unsafe_depth_ = 0;
    std::vector<int> unsafe_uses_;                    // per open `unsafe` block
    std::vector<LoopInfo> loops_;

    Scope& scope() { return *scopes_.back(); }

    void begin_function(FunctionSymbol& symbol, const SourceUnit& unit) {
        symbol_ = &symbol;
        unit_ = &unit;
        fn_ = ctx_.tast_functions.at(&symbol);
        scopes_.clear();
        locals_.clear();
        assigned_.assign(fn_->locals.size(), 1);   // parameters are assigned
        unreachable_ = false;
        no_read_ = false;
        unsafe_depth_ = 0;
        unsafe_uses_.clear();
        loops_.clear();
        scopes_.push_back(Scope::make_block(ctx_.file_scope(*symbol.module())));
        // Parameters live in the body's outermost scope.
        for (const std::unique_ptr<tast::Local>& local : fn_->locals) {
            if (local->name == "_") continue;
            declare_local(*local, LocalKind::Parameter, /*report=*/true);
        }
    }
    void end_function() {
        scopes_.clear();
        locals_.clear();
        fn_ = nullptr;
    }

    // Declares `local` in the current scope. Redeclaring a name in one scope is an
    // error; shadowing an outer scope's is not.
    bool declare_local(tast::Local& local, LocalKind kind, bool report) {
        LocalSymbol& s = ctx_.symbols.add_local(local.name, kind, *symbol_->module(), local.span);
        s.type = local.type;
        s.is_mutable = local.is_mutable;
        const DeclareResult r = scope().declare(s);
        if (!r.ok()) {
            if (report) {
                ctx_.error(*unit_, local.span, "`" + local.name + "` is already declared in this scope",
                           r.existing ? std::vector<diagnostics::Diagnostic>{ctx_.note_at(*r.existing, "first declared here")} : std::vector<diagnostics::Diagnostic>{});
            }
            return false;
        }
        locals_[&s] = &local;
        return true;
    }

    tast::Local& new_local(std::string name, const Type* type, bool is_mutable, source::Span span) {
        tast::Local* l = fn_->add_local(std::move(name), type, is_mutable, /*is_param=*/false, span);
        assigned_.resize(fn_->locals.size(), 0);
        return *l;
    }

    // ---- unsafe ------------------------------------------------------------

    // Notes one unsafe operation; reports it when no `unsafe` block is open.
    bool require_unsafe(source::Span span, const char* what) {
        if (unsafe_depth_ == 0) {
            ctx_.error(*unit_, span, std::string(what) + " requires an `unsafe` block");
            return false;
        }
        for (int& n : unsafe_uses_) ++n;
        return true;
    }

    // ---- blocks and statements --------------------------------------------

    // Checks `block`'s statements in a new scope.
    tast::BlockPtr check_block(const ast::Block& block, bool is_unsafe, bool* terminates) {
        scopes_.push_back(Scope::make_block(scope()));
        tast::BlockPtr out = check_block_in(block, scope(), is_unsafe, terminates);
        scopes_.pop_back();
        return out;
    }

    // Checks `block`'s statements in `target` (the function body's own scope, which
    // already holds the parameters, or a scope the caller just made).
    tast::BlockPtr check_block_in(const ast::Block& block, Scope&, bool is_unsafe, bool* terminates) {
        tast::BlockBuilder builder(block.span, is_unsafe);
        if (is_unsafe) {
            ++unsafe_depth_;
            unsafe_uses_.push_back(0);
        }
        const bool was_unreachable = unreachable_;
        bool terminated = false, warned = false;
        for (const ast::StatementPtr& st : block.statements) {
            if (!st) continue;
            if (terminated && !warned && st->kind != ast::Kind::ErrorStmt) {
                ctx_.warning(*unit_, st->span, "unreachable code");
                warned = true;
            }
            if (terminated) unreachable_ = true;
            if (check_statement(*st, builder)) terminated = true;
        }
        unreachable_ = was_unreachable;
        if (is_unsafe) {
            --unsafe_depth_;
            if (unsafe_uses_.back() == 0) ctx_.warning(*unit_, block.span, "this `unsafe` block contains no unsafe operation");
            unsafe_uses_.pop_back();
        }
        if (terminates) *terminates = terminated;
        return builder.finish();
    }

    // One statement. Returns whether it terminates (draft: Statements > Termination).
    bool check_statement(const ast::Node& st, tast::BlockBuilder& out) {
        switch (st.kind) {
            case ast::Kind::Block: {
                bool t = false;
                out.add(check_block(static_cast<const ast::Block&>(st), false, &t));
                return t;
            }
            case ast::Kind::UnsafeBlock: {
                bool t = false;
                const auto& u = static_cast<const ast::UnsafeBlock&>(st);
                if (!u.body) return false;
                scopes_.push_back(Scope::make_block(scope()));
                out.add(check_block_in(*u.body, scope(), true, &t));
                scopes_.pop_back();
                return t;
            }
            case ast::Kind::VarDecl: check_var_decl(static_cast<const ast::VarDecl&>(st), out); return false;
            case ast::Kind::ExprStmt: return check_expr_stmt(static_cast<const ast::ExprStmt&>(st), out);
            case ast::Kind::AssignStmt: check_assign(static_cast<const ast::AssignStmt&>(st), out); return false;
            case ast::Kind::IncDecStmt:
                ctx_.error(*unit_, st.span, "there is no `++` or `--`; write `+= 1` or `-= 1`");
                return false;
            case ast::Kind::ReturnStmt: check_return(static_cast<const ast::ReturnStmt&>(st), out); return true;
            case ast::Kind::BreakStmt:
            case ast::Kind::ContinueStmt: return check_jump(st, out);
            case ast::Kind::IfStmt: {
                bool t = false;
                out.add(check_if(static_cast<const ast::IfStmt&>(st), &t));
                return t;
            }
            case ast::Kind::WhileStmt: return check_while(static_cast<const ast::WhileStmt&>(st), out);
            case ast::Kind::DoWhileStmt: return check_do_while(static_cast<const ast::DoWhileStmt&>(st), out);
            case ast::Kind::DoStmt:
                ctx_.error(*unit_, st.span, "this `do` loop is not supported yet");   // TODO: the draft gives it no semantics
                return false;
            case ast::Kind::ErrorStmt: return false;
            default:
                ctx_.error(*unit_, st.span, "this statement is not supported");
                return false;
        }
    }

    // ---- let / const -------------------------------------------------------

    void check_var_decl(const ast::VarDecl& d, tast::BlockBuilder& out) {
        if (d.storage == ast::StorageKind::Static) {
            ctx_.error(*unit_, d.span, "`static` is only allowed inside an `impl` block");
            return;
        }
        if (d.storage == ast::StorageKind::Const) {
            check_local_constant(d);
            return;
        }
        const std::string_view name = decl_name_text(*unit_, d.name.get());
        const source::Span name_span = d.name ? d.name->span : d.span;
        const bool is_auto = !d.type || d.type->kind == ast::Kind::AutoType;
        const Type* declared = nullptr;
        if (!is_auto) {
            declared = resolver_.resolve(*unit_, scope(), d.type.get(), TypeUse::Value);
            if (!declared) declared = ctx_.registry.error_type();
        }

        tast::ExprPtr init;
        const Type* type = declared;
        if (d.initializer) {
            std::optional<Checked> value = check(*unit_, scope(), *d.initializer);
            if (value) {
                if (is_auto) {
                    std::optional<Expr> node = concrete(*unit_, std::move(*value), d.initializer->span);
                    if (node) {
                        type = (*node)->type;
                        if (is_void(type)) {
                            ctx_.error(*unit_, d.initializer->span, "this expression has no value (it is `void`)");
                            type = ctx_.registry.error_type();
                        } else if (is_nulltype(type)) {
                            ctx_.error(*unit_, d.initializer->span, "`nullptr` needs a pointer type; write the type instead of `auto`");
                            type = ctx_.registry.error_type();
                        } else {
                            init = std::move(*node);
                        }
                    } else {
                        type = ctx_.registry.error_type();
                    }
                } else if (!is_error(declared)) {
                    std::optional<Expr> node = coerced(*unit_, std::move(*value), declared, d.initializer->span);
                    if (node) init = std::move(*node);
                }
            } else if (is_auto) {
                type = ctx_.registry.error_type();
            }
        } else if (is_auto) {
            ctx_.error(*unit_, d.span, "`auto` needs an initializer to give the binding its type");
            type = ctx_.registry.error_type();
        } else {
            if (!d.is_mut) ctx_.error(*unit_, d.span, "a binding without an initializer must be `mut` (`let mut T :: x;`)");
            if (is_ref(declared) || is_ptr(declared)) {
                ctx_.error(*unit_, d.span, "a reference or pointer binding must be initialised where it is declared");
            }
        }
        if (type && is_void(type)) {
            ctx_.error(*unit_, d.type ? d.type->span : d.span, "a binding cannot have type `void`");
            type = ctx_.registry.error_type();
        }
        if (!type) type = ctx_.registry.error_type();

        // The binding comes into scope after its initializer (`let x = x + 1` reads the outer x).
        tast::Local& local = new_local(name.empty() ? "_" : std::string(name), type, d.is_mut, name_span);
        if (!name.empty()) declare_local(local, LocalKind::Let, /*report=*/true);
        assigned_[local.id] = d.initializer ? 1 : 0;
        out.add(tast::make<tast::Let>(d.span, &local, std::move(init)));
    }

    void check_local_constant(const ast::VarDecl& d) {
        const std::string_view name = decl_name_text(*unit_, d.name.get());
        if (name.empty() || !d.name) return;
        if (!detail::valid_constant_name(ctx_, *unit_, d, name)) return;
        if (d.is_mut) ctx_.error(*unit_, d.span, "`const mut` is not allowed; a constant is a value, not a place");
        const bool compile_time = d.name->name_kind == ast::DeclNameKind::CompileTimeName;
        ConstantSymbol& c = ctx_.symbols.add_constant(name, false, *symbol_->module(), d.name->span, compile_time);
        ctx_.record(c, &d, *unit_);
        const Type* type = d.type ? resolver_.resolve(*unit_, scope(), d.type.get(), TypeUse::Value) : nullptr;
        if (!type || d.type->kind == ast::Kind::AutoType) {
            ctx_.error(*unit_, d.span, "a constant needs an explicit type");
            type = ctx_.registry.error_type();
        } else if (is_ref(type)) {
            ctx_.error(*unit_, d.type->span, "a constant cannot have a reference type");
            type = ctx_.registry.error_type();
        }
        c.type = type;
        c.state = ConstState::Failed;
        if (!d.initializer) {
            ctx_.error(*unit_, d.span, "a constant needs a value");
        } else if (!is_error(type)) {
            // Evaluated now, in the scope it is written in: a local constant may use
            // earlier constants but never locals (a local is not a constant name).
            if (std::optional<ConstValue> v = consts_.evaluate(*unit_, scope(), *d.initializer, type)) {
                c.value = std::move(v);
                c.state = ConstState::Evaluated;
            }
        }
        const DeclareResult r = scope().declare(c);
        if (!r.ok()) {
            ctx_.error(*unit_, d.name->span, "`$" + std::string(name) + "` is already declared in this scope",
                       r.existing ? std::vector<diagnostics::Diagnostic>{ctx_.note_at(*r.existing, "first declared here")} : std::vector<diagnostics::Diagnostic>{});
        }
    }

    // ---- expression statements, assignment, return ------------------------

    bool check_expr_stmt(const ast::ExprStmt& st, tast::BlockBuilder& out) {
        if (!st.expression) return false;
        if (st.expression->kind != ast::Kind::CallExpr) {
            ctx_.error(*unit_, st.span, "this expression statement has no effect; only a call (function, method or intrinsic) may be a statement");
            // Still check it, so errors inside it are reported.
            check(*unit_, scope(), *st.expression);
            return false;
        }
        std::optional<Checked> value = check(*unit_, scope(), *st.expression);
        if (!value) return false;
        std::optional<Expr> node = concrete(*unit_, std::move(*value), st.expression->span);
        if (!node) return false;
        bool terminates = false;
        if (const auto* call = tast::as<tast::Call>(node->get())) terminates = call->callee && call->callee->is_noreturn;
        out.add(tast::make<tast::ExprStmt>(st.span, std::move(*node)));
        return terminates;
    }

    static std::optional<Op> compound_op(ast::AssignOp op) {
        switch (op) {
            case ast::AssignOp::Add: return Op::Add;
            case ast::AssignOp::Subtract: return Op::Sub;
            case ast::AssignOp::Multiply: return Op::Mul;
            case ast::AssignOp::Divide: return Op::Div;
            case ast::AssignOp::BitwiseAnd: return Op::BitAnd;
            case ast::AssignOp::BitwiseOr: return Op::BitOr;
            case ast::AssignOp::BitwiseXor: return Op::BitXor;
            case ast::AssignOp::ShiftLeft: return Op::Shl;
            case ast::AssignOp::ShiftRight: return Op::Shr;
            default: return std::nullopt;
        }
    }

    void check_assign(const ast::AssignStmt& st, tast::BlockBuilder& out) {
        std::optional<Op> compound;
        if (st.op != ast::AssignOp::Assign) {
            compound = compound_op(st.op);
            if (!compound) {
                ctx_.error(*unit_, st.span, "this compound assignment does not exist");
                return;
            }
        }
        if (!st.target || !st.value) return;
        // `x = e;` is not a read of `x`, but `x += e;` is.
        const bool whole_local = !compound && is_plain_name(*st.target);
        no_read_ = whole_local;
        std::optional<Checked> target = check(*unit_, scope(), *st.target);
        no_read_ = false;
        std::optional<Checked> value = check(*unit_, scope(), *st.value);
        if (!target || !value) return;
        if (target->is_pending()) {
            ctx_.error(*unit_, st.target->span, "cannot assign to a literal");
            return;
        }
        Expr place = target->take_node();
        // Assigning to a reference writes its referent.
        if (const RefType* r = as_ref(place->type)) {
            const source::Span s = place->span;
            place = tast::make<tast::ReadRef>(s, r->pointee(), std::move(place));
        }
        if (!tast::is_place(place->category)) {
            ctx_.error(*unit_, st.target->span, "the left side of an assignment must be a place");
            return;
        }
        if (place->category != tast::Category::MutPlace) {
            ctx_.error(*unit_, st.target->span, "cannot assign to an immutable place" + immutability_hint(*place));
            return;
        }
        const Type* pt = place->type;
        if (is_error(pt)) return;

        std::optional<Expr> v;
        if (compound && (*compound == Op::Shl || *compound == Op::Shr)) {
            if (!is_integer(pt)) {
                ctx_.error(*unit_, st.span, "`<<=` and `>>=` need an integer place, not `" + ty(pt) + "`");
                return;
            }
            v = concrete(*unit_, read_value(std::move(*value)), st.value->span);
            if (v && !is_integer((*v)->type)) {
                ctx_.error(*unit_, st.value->span, "a shift count must be an integer");
                return;
            }
        } else if (compound && is_ptr(pt)) {
            if (*compound != Op::Add && *compound != Op::Sub) {
                ctx_.error(*unit_, st.span, "only `+=` and `-=` apply to a pointer");
                return;
            }
            v = coerced(*unit_, std::move(*value), ctx_.registry.primitive(TypeKind::Usize), st.value->span);
            if (!v) return;
        } else {
            if (compound && !operator_applies(*compound, pt)) {
                ctx_.error(*unit_, st.span, "this operator cannot be applied to `" + ty(pt) + "`");
                return;
            }
            v = coerced(*unit_, std::move(*value), pt, st.value->span);
        }
        if (!v) return;
        if (whole_local) mark_assigned(*place);
        out.add(tast::make<tast::Assign>(st.span, compound, std::move(place), std::move(*v)));
    }

    bool is_plain_name(const ast::Node& n) const {
        if (n.kind == ast::Kind::ParenExpr) return is_plain_name(*static_cast<const ast::ParenExpr&>(n).expression);
        if (n.kind != ast::Kind::NameRef) return false;
        const auto& ref = static_cast<const ast::NameRef&>(n);
        return ref.path && ref.path->segments.size() == 1;
    }

    void mark_assigned(const tast::Expr& place) {
        if (const auto* l = tast::as<tast::LocalRef>(&place)) assigned_[l->local->id] = 1;
    }

    static std::string immutability_hint(const tast::Expr& e) {
        if (const auto* l = tast::as<tast::LocalRef>(&e)) {
            return l->local->is_param ? " (parameters are immutable; use `&mut T` or `*mut T` for mutable access)"
                                      : " (declare `" + l->local->name + "` with `let mut`)";
        }
        return "";
    }

    void check_return(const ast::ReturnStmt& st, tast::BlockBuilder& out) {
        if (fn_->is_noreturn) {
            ctx_.error(*unit_, st.span, "`return` is not allowed in a `$[noreturn]` function");
            return;
        }
        const Type* ret = fn_->return_type;
        if (!st.expression) {
            if (!is_void(ret) && !is_error(ret)) ctx_.error(*unit_, st.span, "this function returns `" + ty(ret) + "`; `return` needs a value");
            out.add(tast::make<tast::Return>(st.span, nullptr));
            return;
        }
        std::optional<Checked> value = check(*unit_, scope(), *st.expression);
        if (!value) return;
        if (is_void(ret)) {
            ctx_.error(*unit_, st.expression->span, "this function returns `void`; `return` takes no value");
            return;
        }
        std::optional<Expr> node = coerced(*unit_, std::move(*value), ret, st.expression->span);
        if (node) out.add(tast::make<tast::Return>(st.span, std::move(*node)));
    }

    bool check_jump(const ast::Node& st, tast::BlockBuilder& out) {
        const bool is_break = st.kind == ast::Kind::BreakStmt;
        if (loops_.empty()) {
            ctx_.error(*unit_, st.span, std::string("`") + (is_break ? "break" : "continue") + "` outside a loop");
            return true;
        }
        (is_break ? loops_.back().breaks : loops_.back().continues).push_back(assigned_);
        if (is_break) out.add(tast::make<tast::Break>(st.span));
        else out.add(tast::make<tast::Continue>(st.span));
        return true;
    }

    // ---- control flow ------------------------------------------------------

    std::optional<Expr> check_condition(const ast::Node* cond, const char* what) {
        if (!cond) return std::nullopt;
        std::optional<Checked> c = check(*unit_, scope(), *cond);
        if (!c) return std::nullopt;
        if (!c->is_pending() && !is_error(c->type()) && c->type() != ctx_.registry.primitive(TypeKind::Bool) &&
            !(as_ref(c->type()) && as_ref(c->type())->pointee()->kind == TypeKind::Bool)) {
            ctx_.error(*unit_, cond->span, std::string("the condition of ") + what + " must be `bool`, not `" + ty(c->type()) + "`");
            return std::nullopt;
        }
        return coerced(*unit_, std::move(*c), ctx_.registry.primitive(TypeKind::Bool), cond->span);
    }

    static bool is_literal_true(const ast::Node& n) {
        if (n.kind == ast::Kind::ParenExpr) return is_literal_true(*static_cast<const ast::ParenExpr&>(n).expression);
        return n.kind == ast::Kind::BoolLit && static_cast<const ast::BoolLit&>(n).value;
    }

    static void intersect(std::vector<char>& into, const std::vector<char>& other) {
        for (size_t i = 0; i < into.size() && i < other.size(); ++i) into[i] = into[i] && other[i];
    }
    static std::vector<char> all_assigned(size_t n) { return std::vector<char>(n, 1); }

    tast::StmtPtr check_if(const ast::IfStmt& st, bool* terminates) {
        std::optional<Expr> cond = check_condition(st.condition.get(), "`if`");
        const std::vector<char> before = assigned_;

        bool then_terminates = false;
        tast::BlockPtr then_block = st.then_block ? check_block(*st.then_block, false, &then_terminates)
                                                  : tast::BlockBuilder(st.span).finish();
        const std::vector<char> after_then = assigned_;

        assigned_ = before;
        bool else_terminates = false;
        tast::StmtPtr else_branch;
        const bool has_else = st.else_branch != nullptr;
        if (has_else) {
            if (st.else_branch->kind == ast::Kind::IfStmt) {
                else_branch = check_if(static_cast<const ast::IfStmt&>(*st.else_branch), &else_terminates);
            } else if (st.else_branch->kind == ast::Kind::Block) {
                else_branch = check_block(static_cast<const ast::Block&>(*st.else_branch), false, &else_terminates);
            }
        }
        const std::vector<char> after_else = assigned_;

        // Join: a branch that terminates contributes nothing.
        if (then_terminates && has_else && else_terminates) assigned_ = all_assigned(before.size());
        else if (then_terminates) assigned_ = after_else;
        else if (has_else && else_terminates) assigned_ = after_then;
        else {
            assigned_ = after_then;
            intersect(assigned_, after_else);
        }
        *terminates = has_else && then_terminates && else_terminates;
        if (!cond) return tast::make<tast::Block>(st.span);   // an error was reported; keep the tree well formed
        return tast::make<tast::If>(st.span, std::move(*cond), std::move(then_block), std::move(else_branch));
    }

    bool check_while(const ast::WhileStmt& st, tast::BlockBuilder& out) {
        std::optional<Expr> cond = check_condition(st.condition.get(), "`while`");
        const std::vector<char> before = assigned_;
        loops_.emplace_back();
        bool body_terminates = false;
        tast::BlockPtr body = st.body ? check_block(*st.body, false, &body_terminates) : tast::BlockBuilder(st.span).finish();
        LoopInfo info = std::move(loops_.back());
        loops_.pop_back();

        const bool forever = st.condition && is_literal_true(*st.condition);
        bool terminates = false;
        if (forever) {
            // The loop only ends at a `break`; a binding is assigned after it if it is at every break.
            if (info.breaks.empty()) {
                terminates = true;
                assigned_ = all_assigned(before.size());
            } else {
                assigned_ = info.breaks.front();
                for (const auto& b : info.breaks) intersect(assigned_, b);
            }
        } else {
            assigned_ = before;
        }
        if (cond) out.add(tast::make<tast::While>(st.span, std::move(*cond), std::move(body)));
        return terminates;
    }

    bool check_do_while(const ast::DoWhileStmt& st, tast::BlockBuilder& out) {
        loops_.emplace_back();
        bool body_terminates = false;
        tast::BlockPtr body = st.body ? check_block(*st.body, false, &body_terminates) : tast::BlockBuilder(st.span).finish();
        LoopInfo info = std::move(loops_.back());
        loops_.pop_back();

        // The condition runs after the body (or after a `continue`).
        std::vector<char> at_condition = assigned_;
        if (body_terminates) at_condition = all_assigned(assigned_.size());
        for (const auto& c : info.continues) intersect(at_condition, c);
        assigned_ = at_condition;
        std::optional<Expr> cond = check_condition(st.condition.get(), "`do ... while`");

        const bool forever = st.condition && is_literal_true(*st.condition);
        const bool reaches_condition = !body_terminates || !info.continues.empty();
        std::vector<char> after = assigned_;
        if (!reaches_condition) after = all_assigned(assigned_.size());
        for (const auto& b : info.breaks) intersect(after, b);
        assigned_ = after;
        if (cond) out.add(tast::make<tast::DoWhile>(st.span, std::move(body), std::move(*cond)));
        if (forever) return info.breaks.empty();
        return !reaches_condition && info.breaks.empty();
    }

    // Declared below the class, in body_checker_expr.h-style sections.
    friend struct BodyCheckerAccess;

    // ---- calls (see body_checker.h, second half) --------------------------

    struct Arg {
        Checked value;
        source::Span span;
        bool ref_form = false;   // written as `$ref(...)`
    };

    std::optional<std::vector<Arg>> check_arguments(const ast::CallExpr& call);
    std::optional<Checked> check_call(const SourceUnit& unit, Scope& scope, const ast::CallExpr& call);
    std::optional<Checked> call_intrinsic(const ast::CallExpr& call, const IntrinsicInfo& info);
    std::optional<Checked> call_function(const ast::CallExpr& call, const std::string& what, const std::vector<FunctionSymbol*>& candidates,
                                         std::vector<Arg> args);
    std::optional<Checked> call_method(const ast::CallExpr& call, const ast::FieldExpr& callee);
    std::optional<Checked> check_field(const ast::FieldExpr& e);
    std::optional<Checked> check_index(const ast::IndexExpr& e);
    std::optional<Checked> check_deref(const ast::UnaryExpr& e);
    std::optional<Checked> check_address_of(const ast::Node& node, bool is_ref, bool is_mut, const ast::Node& place);
    std::optional<Checked> check_pointer_binary(const SourceUnit& unit, Op op, Checked l, Checked r, source::Span span);
    std::optional<Checked> static_ref(const SourceUnit& unit, Scope& scope, const std::vector<PathPart>& parts, source::Span span);
    std::optional<Checked> local_ref(LocalSymbol* symbol, source::Span span);
    std::optional<Checked> finish_call(const ast::CallExpr& call, const std::string& what, const FunctionSymbol& fn, std::vector<Arg> args,
                                       std::optional<Expr> receiver);
    bool resolve_callee(const SourceUnit& unit, Scope& scope, const std::vector<PathPart>& parts, source::Span span,
                        std::vector<FunctionSymbol*>& out);
    void report_no_match(const ast::CallExpr& call, const std::string& what, const std::vector<FunctionSymbol*>& candidates,
                         const std::vector<Arg>& args, bool method);
    std::string describe_args(const std::vector<Arg>& args) const;
};


// ---------------------------------------------------------------------------
// Names
// ---------------------------------------------------------------------------

inline std::optional<Checked> BodyChecker::check_name(const SourceUnit& unit, Scope& scope, const ast::NameRef& ref) {
    if (!ref.path) return std::nullopt;
    const std::vector<PathPart> parts = path_parts(unit, *ref.path);
    if (parts.empty()) return std::nullopt;
    const PathPart& last = parts.back();

    if (last.kind == ast::PathSegmentKind::CompileTimeName) {
        if (parts.size() == 1) {
            if (const IntrinsicInfo* i = find_intrinsic(last.name)) {
                ctx_.error(unit, ref.span, "`$" + std::string(i->name) + "` is an intrinsic, written " + std::string(i->shape));
                return std::nullopt;
            }
        }
        return constant_ref(unit, scope, ref);
    }
    if (last.kind == ast::PathSegmentKind::TypeName) {
        ctx_.error(unit, ref.span, "`%" + std::string(last.name) + "` is a type, not a value");
        return std::nullopt;
    }
    if (parts.size() > 1) return static_ref(unit, scope, parts, ref.span);

    const Name name = ctx_.symbols.find_name(last.name);
    const Scope::Found found = name ? scope.lookup(name, Sigil::None) : Scope::Found{};
    if (!found) {
        ctx_.error(unit, ref.span, "unknown name `" + std::string(last.name) + "`");
        return std::nullopt;
    }
    if (found.entry->is_function_set()) {
        ctx_.error(unit, ref.span, "`" + std::string(last.name) + "` is a function, not a value; call it (functions cannot be passed around)");
        return std::nullopt;
    }
    if (found.entry->symbol->kind == SymbolKind::Constant) return constant_ref(unit, scope, ref);
    if (found.entry->symbol->kind != SymbolKind::Local) {
        ctx_.error(unit, ref.span, "`" + std::string(last.name) + "` is not a value");
        return std::nullopt;
    }
    return local_ref(static_cast<LocalSymbol*>(found.entry->symbol), ref.span);
}


inline std::optional<Checked> BodyChecker::local_ref(LocalSymbol* symbol, source::Span span) {
    auto it = locals_.find(symbol);
    if (it == locals_.end()) {
        ctx_.error(*unit_, span, "`" + std::string(symbol->name.view()) + "` is not a binding of this function");
        return std::nullopt;
    }
    tast::Local* local = it->second;
    if (!no_read_ && !unreachable_ && !assigned_[local->id]) {
        ctx_.error(*unit_, span, "`" + local->name + "` is used before it is definitely assigned");
        return std::nullopt;
    }
    return Checked::concrete(tast::make<tast::LocalRef>(span, local));
}

// `%T.name` and `mod.%T.name`: an impl's `static` binding.
inline std::optional<Checked> BodyChecker::static_ref(const SourceUnit& unit, Scope& scope, const std::vector<PathPart>& parts,
                                                      source::Span span) {
    const PathPart& last = parts.back();
    if (parts[parts.size() - 2].kind != ast::PathSegmentKind::TypeName) {
        ctx_.error(unit, span, "`" + std::string(last.name) + "` is not a value: modules hold only functions and constants");
        return std::nullopt;
    }
    const std::vector<PathPart> type_parts(parts.begin(), parts.end() - 1);
    TypeSymbol* type = resolver_.resolve_type_parts(unit, scope, type_parts);
    if (!type) return std::nullopt;
    const Name name = ctx_.symbols.find_name(last.name);
    const Member* m = name ? type->find_member(name) : nullptr;
    if (!m) {
        ctx_.error(unit, last.span, "type `%" + std::string(type->name.view()) + "` has no member `" + std::string(last.name) + "`");
        return std::nullopt;
    }
    if (m->kind == Member::Kind::Functions) {
        ctx_.error(unit, last.span, "`" + std::string(last.name) + "` is a function, not a value; call it");
        return std::nullopt;
    }
    if (m->kind == Member::Kind::Constant) {
        ctx_.error(unit, last.span, "`" + std::string(last.name) + "` is a constant; write `%" + std::string(type->name.view()) + ".$" +
                                       std::string(last.name) + "`");
        return std::nullopt;
    }
    if (!type->member_visible_from(*m, nullptr, *scope.module())) {
        ctx_.error(unit, last.span, "static `" + std::string(last.name) + "` is private", {ctx_.note_at(*m->static_binding, "declared here")});
        return std::nullopt;
    }
    auto g = ctx_.tast_globals.find(m->static_binding);
    if (g == ctx_.tast_globals.end()) return std::nullopt;   // its type failed to resolve; already reported
    return Checked::concrete(tast::make<tast::GlobalRef>(span, g->second));
}

// ---------------------------------------------------------------------------
// Everything that is not shared with constants
// ---------------------------------------------------------------------------

inline std::optional<Checked> BodyChecker::check_other(const SourceUnit& unit, Scope& scope, const ast::Node& node) {
    switch (node.kind) {
        case ast::Kind::CallExpr: return check_call(unit, scope, static_cast<const ast::CallExpr&>(node));
        case ast::Kind::FieldExpr: return check_field(static_cast<const ast::FieldExpr&>(node));
        case ast::Kind::IndexExpr: return check_index(static_cast<const ast::IndexExpr&>(node));
        case ast::Kind::UnaryExpr: return check_deref(static_cast<const ast::UnaryExpr&>(node));
        case ast::Kind::RefExpr: {
            const auto& e = static_cast<const ast::RefExpr&>(node);
            return e.place ? check_address_of(node, e.intrinsic == ast::RefPtrKind::Ref, e.is_mut, *e.place) : std::nullopt;
        }
        case ast::Kind::PtrExpr: {
            const auto& e = static_cast<const ast::PtrExpr&>(node);
            return e.place ? check_address_of(node, e.intrinsic == ast::RefPtrKind::Ref, e.is_mut, *e.place) : std::nullopt;
        }
        case ast::Kind::SelfExpr: {
            const Name self = ctx_.symbols.find_name("self");
            const Scope::Found found = self ? scope.lookup(self, Sigil::None) : Scope::Found{};
            if (!found || !found.entry->symbol || found.entry->symbol->kind != SymbolKind::Local) {
                ctx_.error(unit, node.span, "`self` can only be used inside a method");
                return std::nullopt;
            }
            return local_ref(static_cast<LocalSymbol*>(found.entry->symbol), node.span);
        }
        default: return unsupported(unit, node, "this expression is not supported here");
    }
}

inline std::optional<Checked> BodyChecker::check_address_of(const ast::Node& node, bool is_ref, bool is_mut, const ast::Node& place) {
    std::optional<Checked> operand = check(*unit_, scope(), place);
    if (!operand) return std::nullopt;
    if (operand->is_pending()) {
        ctx_.error(*unit_, place.span, std::string("`") + (is_ref ? "$ref" : "$ptr") + "` needs a place, not a literal");
        return std::nullopt;
    }
    const tast::Category category = operand->node()->category;
    const AddressResult r = address_of(ctx_.registry, is_ref, is_mut, operand->type(), category);
    switch (r.error) {
        case AddressError::None: break;
        case AddressError::NotAPlace:
            ctx_.error(*unit_, place.span, std::string("`") + (is_ref ? "$ref" : "$ptr") + "` needs a place (a variable, a field, an element or `*p`), not a value");
            return std::nullopt;
        case AddressError::NeedsMutablePlace:
            ctx_.error(*unit_, place.span, std::string("`") + (is_ref ? "$ref" : "$ptr") + "(mut ...)` needs a mutable place");
            return std::nullopt;
        case AddressError::UnsizedOperand:
            ctx_.error(*unit_, place.span, "cannot take the address of a `" + ty(operand->type()) + "`");
            return std::nullopt;
    }
    if (is_error(r.type)) return std::nullopt;
    switch (r.form) {
        case AddressForm::OfPlace:
            return Checked::concrete(tast::make<tast::AddrOf>(node.span, r.type, operand->take_node(), is_mut, is_ref));
        case AddressForm::CopyOfRef: {
            std::optional<Expr> copy = coerced(*unit_, std::move(*operand), r.type, node.span);
            if (!copy) return std::nullopt;
            return Checked::concrete(std::move(*copy));
        }
        case AddressForm::ThroughRef: {
            const RefType* ref = as_ref(operand->type());
            Expr referent = tast::make<tast::ReadRef>(place.span, ref->pointee(), operand->take_node());
            return Checked::concrete(tast::make<tast::AddrOf>(node.span, r.type, std::move(referent), is_mut, is_ref));
        }
    }
    return std::nullopt;
}

inline std::optional<Checked> BodyChecker::check_deref(const ast::UnaryExpr& e) {
    std::optional<Checked> operand = check(*unit_, scope(), *e.operand);
    if (!operand) return std::nullopt;
    if (operand->is_pending() || is_nulltype(operand->type())) {
        ctx_.error(*unit_, e.span, "cannot dereference a literal");
        return std::nullopt;
    }
    const Type* t = operand->type();
    if (is_error(t)) return std::nullopt;
    if (is_ref(t)) {
        ctx_.error(*unit_, e.span, "cannot dereference `" + ty(t) + "`: a reference is read where its referent is expected, so `*` is only for raw pointers");
        return std::nullopt;
    }
    const PtrType* p = as_ptr(t);
    if (!p) {
        ctx_.error(*unit_, e.span, "cannot dereference `" + ty(t) + "`; `*` applies to a raw pointer");
        return std::nullopt;
    }
    if (is_void(p->pointee())) {
        ctx_.error(*unit_, e.span, "cannot dereference `" + ty(t) + "`: it points at memory of unknown type; `$cast` it to a typed pointer first");
        return std::nullopt;
    }
    require_unsafe(e.span, "dereferencing a raw pointer");
    return Checked::concrete(tast::make<tast::Deref>(e.span, p->pointee(), operand->take_node()));
}

// ---------------------------------------------------------------------------
// Fields and indexing
// ---------------------------------------------------------------------------

inline std::optional<Checked> BodyChecker::check_field(const ast::FieldExpr& e) {
    std::optional<Checked> base = check(*unit_, scope(), *e.base);
    if (!base) return std::nullopt;
    const std::string field_name(strip_sigil(text_of(*unit_, e.field), '%'));
    if (base->is_pending()) {
        ctx_.error(*unit_, e.span, "a literal has no field `" + field_name + "`");
        return std::nullopt;
    }
    Checked value = std::move(*base);
    const Type* t = value.type();
    if (is_error(t)) return std::nullopt;
    Expr node = value.take_node();
    if (const RefType* r = as_ref(t)) {   // field access goes through a reference
        node = tast::make<tast::ReadRef>(node->span, r->pointee(), std::move(node));
        t = r->pointee();
    }
    const StructType* st = as_struct(t);
    if (!st) {
        ctx_.error(*unit_, e.span, t->kind == TypeKind::Str && field_name == "length"
                                       ? "`length` is a method; write `s.length()`"
                                       : "`" + ty(t) + "` has no field `" + field_name + "`");
        return std::nullopt;
    }
    if (!st->is_complete()) return std::nullopt;
    const StructField* field = st->find_field(field_name);
    const TypeSymbol* ts = ctx_.symbols.type_symbol(t);
    if (!field) {
        const Name n = ctx_.symbols.find_name(field_name);
        const bool method = ts && n && ts->find_member(n);
        ctx_.error(*unit_, e.span, method ? "`" + field_name + "` is a member function of `" + ty(t) + "`, not a field; call it as `v." + field_name + "(...)`"
                                          : "`" + ty(t) + "` has no field `" + field_name + "`");
        return std::nullopt;
    }
    if (!field->is_public && ts && ts->module() != scope().module()) {
        ctx_.error(*unit_, e.field, "field `" + field_name + "` of `" + ty(t) + "` is private to module `" + ts->module()->path + "`");
        return std::nullopt;
    }
    const size_t index = static_cast<size_t>(field - st->fields().data());
    return Checked::concrete(tast::make<tast::Field>(e.span, field->type, std::move(node), index));
}

inline std::optional<Checked> BodyChecker::check_index(const ast::IndexExpr& e) {
    std::optional<Checked> base = check(*unit_, scope(), *e.base);
    std::optional<Checked> index = check(*unit_, scope(), *e.index);
    if (!base || !index) return std::nullopt;
    if (base->is_pending()) {
        ctx_.error(*unit_, e.span, "cannot index a literal");
        return std::nullopt;
    }
    const Type* bt = base->type();
    if (is_error(bt)) return std::nullopt;
    Expr bnode = base->take_node();
    if (const RefType* r = as_ref(bt)) {
        bnode = tast::make<tast::ReadRef>(bnode->span, r->pointee(), std::move(bnode));
        bt = r->pointee();
    }
    const Type* usize = ctx_.registry.primitive(TypeKind::Usize);
    if (const PtrType* p = as_ptr(bt)) {
        if (is_void(p->pointee())) {
            ctx_.error(*unit_, e.span, "cannot index `" + ty(bt) + "`: it points at memory of unknown type");
            return std::nullopt;
        }
        std::optional<Expr> idx;
        if (index->is_pending()) idx = coerced(*unit_, std::move(*index), usize, e.index->span);
        else idx = coerced(*unit_, read_value(std::move(*index)), index->type(), e.index->span);
        if (!idx) return std::nullopt;
        if ((*idx)->type->kind != TypeKind::Usize && (*idx)->type->kind != TypeKind::Isize) {
            ctx_.error(*unit_, e.index->span, "a pointer index must be `usize` or `isize`, not `" + ty((*idx)->type) + "`");
            return std::nullopt;
        }
        require_unsafe(e.span, "indexing a raw pointer");
        return Checked::concrete(tast::make<tast::Index>(e.span, p->pointee(), std::move(bnode), std::move(*idx)));
    }
    const Type* element = nullptr;
    if (const ArrayType* a = as_array(bt)) element = a->element();
    else if (bt->kind == TypeKind::Str) element = ctx_.registry.primitive(TypeKind::U8);
    if (!element) {
        ctx_.error(*unit_, e.span, "cannot index `" + ty(bt) + "`; indexing applies to arrays, `str` and raw pointers");
        return std::nullopt;
    }
    std::optional<Expr> idx = coerced(*unit_, std::move(*index), usize, e.index->span);   // an unsuffixed literal is `usize`
    if (!idx) return std::nullopt;
    return Checked::concrete(tast::make<tast::Index>(e.span, element, std::move(bnode), std::move(*idx)));
}

// ---------------------------------------------------------------------------
// Calls
// ---------------------------------------------------------------------------

inline std::optional<std::vector<BodyChecker::Arg>> BodyChecker::check_arguments(const ast::CallExpr& call) {
    std::vector<Arg> out;
    bool ok = true;
    for (const ast::ExpressionPtr& a : call.arguments) {
        if (!a) { ok = false; continue; }
        std::optional<Checked> c = check(*unit_, scope(), *a);
        if (!c) { ok = false; continue; }
        const ast::Node* inner = a.get();
        while (inner->kind == ast::Kind::ParenExpr) inner = static_cast<const ast::ParenExpr&>(*inner).expression.get();
        out.push_back({std::move(*c), a->span, inner->kind == ast::Kind::RefExpr});
    }
    if (!ok) return std::nullopt;
    return out;
}

namespace detail {

inline std::string signature_text(const FunctionSymbol& f) {
    std::string s;
    if (f.owner_type) s += "%" + std::string(f.owner_type->name.view()) + (f.is_method() ? "%" : ".");
    s += std::string(f.name.view()) + "(";
    bool first = true;
    if (f.is_method()) {
        s += f.signature.receiver == ReceiverForm::Ref ? "&self" : f.signature.receiver == ReceiverForm::RefMut ? "&mut self" : "self";
        first = false;
    }
    for (const Type* p : f.signature.parameters) {
        if (!first) s += ", ";
        first = false;
        s += to_string(p, true);
    }
    return s + ")";
}

} // namespace detail

namespace overload {

struct Viable {
    const FunctionSymbol* fn;
    std::vector<Conversion> conversions;
};
enum class Outcome : uint8_t { Chosen, NoMatch, Ambiguous };
struct Result {
    Outcome outcome = Outcome::NoMatch;
    const FunctionSymbol* chosen = nullptr;
    std::vector<const FunctionSymbol*> tied;
};

// `a` dominates `b`: no worse on every argument, strictly better on one.
inline bool dominates(const Viable& a, const Viable& b) {
    bool better = false;
    for (size_t k = 0; k < a.conversions.size(); ++k) {
        const ConversionOrder o = compare_conversions(a.conversions[k], b.conversions[k]);
        if (o == ConversionOrder::Worse || o == ConversionOrder::Incomparable) return false;
        if (o == ConversionOrder::Better) better = true;
    }
    return better;
}

} // namespace overload

// Functions > Overloading, steps 1-6. `values[i]` is the checked argument,
// `ref_form[i]` says it was written `$ref(...)`.
template <class Arg>
overload::Result pick_overload(TypeRegistry& registry, const std::vector<FunctionSymbol*>& candidates, const std::vector<Arg>& args) {
    using namespace overload;
    std::vector<Viable> viable;
    for (const FunctionSymbol* f : candidates) {
        const auto& params = f->signature.parameters;
        if (params.size() != args.size()) continue;
        Viable v{f, {}};
        bool ok = true;
        for (size_t k = 0; k < args.size() && ok; ++k) {
            const Checked& arg = args[k].value;
            Conversion c;
            if (is_error(params[k]) || is_error(arg.type())) c = Conversion{ConversionKind::Exact};   // already reported
            else if (arg.is_pending()) c = arg.pending_value().can_become(params[k]) ? Conversion{ConversionKind::Exact} : Conversion{};
            else c = argument_conversion(arg.type(), params[k]);
            if (args[k].ref_form && !is_ref(params[k]) && !is_error(params[k])) c = Conversion{};
            if (!c.valid()) ok = false;
            v.conversions.push_back(c);
        }
        if (ok) viable.push_back(std::move(v));
    }
    Result r;
    if (viable.empty()) return r;
    if (viable.size() == 1) {
        r.outcome = Outcome::Chosen;
        r.chosen = viable[0].fn;
        return r;
    }
    // The chosen candidate must dominate every other viable candidate.
    for (const Viable& a : viable) {
        bool beats_all = true;
        for (const Viable& b : viable) {
            if (&a != &b && !dominates(a, b)) { beats_all = false; break; }
        }
        if (beats_all) {
            r.outcome = Outcome::Chosen;
            r.chosen = a.fn;
            return r;
        }
    }
    // Ambiguous: the tied candidates are those nobody dominates.
    std::vector<const Viable*> tied;
    for (const Viable& a : viable) {
        bool dominated = false;
        for (const Viable& b : viable) {
            if (&a != &b && dominates(b, a)) { dominated = true; break; }
        }
        if (!dominated) tied.push_back(&a);
    }
    // Step 6, defaulting last: keep the tied candidates in which every unsuffixed
    // literal has its default type.
    std::vector<const Viable*> kept;
    for (const Viable* c : tied) {
        bool all_default = true;
        for (size_t k = 0; k < args.size() && all_default; ++k) {
            if (!args[k].value.is_pending()) continue;
            const Type* provisional = args[k].value.type();
            const Type* param = c->fn->signature.parameters[k];
            const Type* wanted = nullptr;
            switch (provisional->kind) {
                case TypeKind::IntLiteral: {
                    bool every_float = true;   // an integer literal that every tied candidate makes a float defaults to f64
                    for (const Viable* t : tied) every_float = every_float && is_float(t->fn->signature.parameters[k]);
                    wanted = registry.primitive(every_float ? TypeKind::F64 : TypeKind::I32);
                    break;
                }
                case TypeKind::FloatLiteral: wanted = registry.primitive(TypeKind::F64); break;
                case TypeKind::RuneLiteral: wanted = registry.primitive(TypeKind::Rune); break;
                default: break;
            }
            if (wanted && param != wanted) all_default = false;
        }
        if (all_default) kept.push_back(c);
    }
    if (kept.size() == 1) {
        r.outcome = Outcome::Chosen;
        r.chosen = kept[0]->fn;
        return r;
    }
    r.outcome = Outcome::Ambiguous;
    for (const Viable* c : tied) r.tied.push_back(c->fn);
    return r;
}


inline std::string BodyChecker::describe_args(const std::vector<Arg>& args) const {
    std::string s = "(";
    for (size_t i = 0; i < args.size(); ++i) {
        if (i) s += ", ";
        s += ty(args[i].value.type());
    }
    return s + ")";
}

inline void BodyChecker::report_no_match(const ast::CallExpr& call, const std::string& what, const std::vector<FunctionSymbol*>& candidates,
                                         const std::vector<Arg>& args, bool method) {
    std::vector<diagnostics::Diagnostic> notes;
    for (const FunctionSymbol* f : candidates) notes.push_back(ctx_.note_at(*f, "candidate: " + detail::signature_text(*f)));
    ctx_.error(*unit_, call.span,
               std::string("no ") + (method ? "method" : "function") + " `" + what + "` accepts arguments " + describe_args(args), std::move(notes));
}

// Finds the functions a call path may mean: `f`, `mod.f`, `%T.f`, `mod.%T.f`.
// Reports and returns false if the name is unknown, a method, or private.
inline bool BodyChecker::resolve_callee(const SourceUnit& unit, Scope& scope, const std::vector<PathPart>& parts, source::Span span,
                                        std::vector<FunctionSymbol*>& out) {
    const PathPart& last = parts.back();
    const Name name = ctx_.symbols.find_name(last.name);
    const ModuleSymbol* from = scope.module();
    std::vector<FunctionSymbol*> all;

    if (parts.size() == 1) {
        const Scope::Found found = name ? scope.lookup(name, Sigil::None) : Scope::Found{};
        if (!found) {
            ctx_.error(unit, span, "unknown function `" + std::string(last.name) + "`");
            return false;
        }
        if (!found.entry->is_function_set()) {
            ctx_.error(unit, span, "`" + std::string(last.name) + "` is not a function");
            return false;
        }
        all = found.entry->functions.functions();
        for (FunctionSymbol* f : all) {
            if (f->visible_from(*from)) out.push_back(f);
        }
    } else if (parts[parts.size() - 2].kind == ast::PathSegmentKind::TypeName) {
        const std::vector<PathPart> type_parts(parts.begin(), parts.end() - 1);
        TypeSymbol* type = resolver_.resolve_type_parts(unit, scope, type_parts);
        if (!type) return false;
        const Member* m = name ? type->find_member(name) : nullptr;
        if (!m || m->kind != Member::Kind::Functions) {
            ctx_.error(unit, last.span, "type `%" + std::string(type->name.view()) + "` has no function `" + std::string(last.name) + "`");
            return false;
        }
        all = m->static_functions();
        if (all.empty()) {
            ctx_.error(unit, last.span, "`" + std::string(last.name) + "` is a method; call it on a value: `v." + std::string(last.name) + "(...)`");
            return false;
        }
        for (FunctionSymbol* f : all) {
            if (type->member_visible_from(*m, f, *from)) out.push_back(f);
        }
    } else {
        const ModuleSymbol* target = resolver_.resolve_module_path(unit, *from, parts, parts.size() - 1);
        if (!target) return false;
        const ScopeEntry* entry = name ? ctx_.scopes.file(*target).find_local(name, Sigil::None) : nullptr;
        if (!entry || !entry->is_function_set()) {
            ctx_.error(unit, last.span, "module `" + target->path + "` has no function `" + std::string(last.name) + "`");
            return false;
        }
        all = entry->functions.functions();
        for (FunctionSymbol* f : all) {
            if (f->visible_from(*from)) out.push_back(f);
        }
        ExprChecker::resolver_.mark_import_used(*from, *target);
    }
    if (out.empty()) {
        ctx_.error(unit, span, "function `" + std::string(last.name) + "` is private", {ctx_.note_at(*all.front(), "declared here")});
        return false;
    }
    return true;
}

inline std::optional<Checked> BodyChecker::check_call(const SourceUnit& unit, Scope& scope, const ast::CallExpr& call) {
    if (!call.callee) return std::nullopt;
    if (call.callee->kind == ast::Kind::FieldExpr) return call_method(call, static_cast<const ast::FieldExpr&>(*call.callee));
    if (call.callee->kind != ast::Kind::NameRef) {
        check_arguments(call);
        ctx_.error(unit, call.span, "this expression cannot be called; only functions and methods can");
        return std::nullopt;
    }
    const auto& ref = static_cast<const ast::NameRef&>(*call.callee);
    if (!ref.path) return std::nullopt;
    const std::vector<PathPart> parts = path_parts(unit, *ref.path);
    if (parts.empty()) return std::nullopt;
    const PathPart& last = parts.back();

    if (last.kind == ast::PathSegmentKind::CompileTimeName) {
        const IntrinsicInfo* info = parts.size() == 1 ? find_intrinsic(last.name) : nullptr;
        if (!info) {
            check_arguments(call);
            ctx_.error(unit, call.span, parts.size() == 1 && std::isupper(static_cast<unsigned char>(last.name.empty() ? 'a' : last.name[0]))
                                            ? "`$" + std::string(last.name) + "` is a constant, not a function"
                                            : "unknown intrinsic `$" + std::string(last.name) + "`");
            return std::nullopt;
        }
        if (info->syntax != IntrinsicSyntax::Call) {
            check_arguments(call);
            ctx_.error(unit, call.span, "`$" + std::string(info->name) + "` is written " + std::string(info->shape));
            return std::nullopt;
        }
        return call_intrinsic(call, *info);
    }
    if (last.kind == ast::PathSegmentKind::TypeName) {
        check_arguments(call);
        ctx_.error(unit, call.span, "`%" + std::string(last.name) + "` is a type; struct values are written with a struct literal");
        return std::nullopt;
    }

    std::optional<std::vector<Arg>> args = check_arguments(call);
    std::vector<FunctionSymbol*> candidates;
    if (!resolve_callee(unit, scope, parts, ref.span, candidates) || !args) return std::nullopt;
    std::string what(last.name);
    return call_function(call, what, candidates, std::move(*args));
}

inline std::optional<Checked> BodyChecker::call_function(const ast::CallExpr& call, const std::string& what,
                                                         const std::vector<FunctionSymbol*>& candidates, std::vector<Arg> args) {
    const overload::Result r = pick_overload(ctx_.registry, candidates, args);
    if (r.outcome == overload::Outcome::NoMatch) {
        report_no_match(call, what, candidates, args, false);
        return std::nullopt;
    }
    if (r.outcome == overload::Outcome::Ambiguous) {
        std::vector<diagnostics::Diagnostic> notes;
        for (const FunctionSymbol* f : r.tied) notes.push_back(ctx_.note_at(*f, "could be " + detail::signature_text(*f)));
        ctx_.error(*unit_, call.span, "the call to `" + what + "` is ambiguous for " + describe_args(args) + "; add a suffix or a cast to one argument", std::move(notes));
        return std::nullopt;
    }
    return finish_call(call, what, *r.chosen, std::move(args), std::nullopt);
}

// Converts the arguments to the chosen function's parameter types and builds the call.
inline std::optional<Checked> BodyChecker::finish_call(const ast::CallExpr& call, const std::string&, const FunctionSymbol& fn,
                                                       std::vector<Arg> args, std::optional<Expr> receiver) {
    std::vector<Expr> nodes;
    bool ok = true;
    if (receiver) nodes.push_back(std::move(*receiver));
    for (size_t k = 0; k < args.size(); ++k) {
        std::optional<Expr> n = coerced(*unit_, std::move(args[k].value), fn.signature.parameters[k], args[k].span);
        if (!n) { ok = false; continue; }
        nodes.push_back(std::move(*n));
    }
    if (fn.is_extern) require_unsafe(call.span, "calling an `extern` function");
    if (!ok) return std::nullopt;
    tast::Function* callee = ctx_.tast_functions.at(&fn);
    return Checked::concrete(tast::make<tast::Call>(call.span, callee->return_type, callee, std::move(nodes)));
}

// ---------------------------------------------------------------------------
// Method calls: `value.name(args)`
// ---------------------------------------------------------------------------

inline std::optional<Checked> BodyChecker::call_method(const ast::CallExpr& call, const ast::FieldExpr& callee) {
    std::optional<Checked> base = check(*unit_, scope(), *callee.base);
    std::optional<std::vector<Arg>> args = check_arguments(call);
    if (!base || !args) return std::nullopt;
    const std::string name(strip_sigil(text_of(*unit_, callee.field), '%'));
    if (base->is_pending()) {
        ctx_.error(*unit_, call.span, "a literal has no method `" + name + "`");
        return std::nullopt;
    }
    const Type* bt = base->type();
    if (is_error(bt)) return std::nullopt;
    const RefType* via_ref = as_ref(bt);
    const Type* value_type = via_ref ? via_ref->pointee() : bt;
    const tast::Category category = base->node()->category;
    const source::Span base_span = base->span();

    auto read_base = [&]() -> Expr {
        Expr n = base->take_node();
        if (via_ref) n = tast::make<tast::ReadRef>(base_span, value_type, std::move(n));
        return n;
    };

    if (value_type->kind == TypeKind::Str) {
        if (name != "length" || !args->empty()) {
            ctx_.error(*unit_, call.span, name == "length" ? "`length` takes no arguments" : "`str` has no method `" + name + "`");
            return std::nullopt;
        }
        return Checked::concrete(tast::make<tast::StrLength>(call.span, ctx_.registry.primitive(TypeKind::Usize), read_base()));
    }
    const StructType* st = as_struct(value_type);
    const TypeSymbol* ts = st ? ctx_.symbols.type_symbol(value_type) : nullptr;
    if (!ts) {
        ctx_.error(*unit_, call.span, "`" + ty(value_type) + "` has no method `" + name + "`");
        return std::nullopt;
    }
    const Name n = ctx_.symbols.find_name(name);
    const Member* m = n ? ts->find_member(n) : nullptr;
    if (!m || m->kind != Member::Kind::Functions) {
        const bool field = st->is_complete() && st->find_field(name);
        ctx_.error(*unit_, call.span, field ? "`" + name + "` is a field of `" + ty(value_type) + "`, not a method; write `v." + name + "` without parentheses"
                                            : "`" + ty(value_type) + "` has no method `" + name + "`");
        return std::nullopt;
    }
    std::vector<FunctionSymbol*> methods = m->methods();
    if (methods.empty()) {
        ctx_.error(*unit_, call.span, "`" + name + "` is a static function; call it as `%" + std::string(ts->name.view()) + "." + name + "(...)`");
        return std::nullopt;
    }
    std::vector<FunctionSymbol*> visible;
    for (FunctionSymbol* f : methods) {
        if (ts->member_visible_from(*m, f, *scope().module())) visible.push_back(f);
    }
    if (visible.empty()) {
        ctx_.error(*unit_, call.span, "method `" + name + "` is private", {ctx_.note_at(*methods.front(), "declared here")});
        return std::nullopt;
    }

    // The receiver: by value, or `&self` / `&mut self` tried in that order of preference.
    bool by_value = false;
    for (const FunctionSymbol* f : visible) by_value = by_value || f->signature.receiver == ReceiverForm::Value;
    std::vector<ReceiverForm> tiers;
    if (by_value) tiers = {ReceiverForm::Value};
    else if (via_ref) tiers = via_ref->is_mut() ? std::vector<ReceiverForm>{ReceiverForm::RefMut, ReceiverForm::Ref}
                                                : std::vector<ReceiverForm>{ReceiverForm::Ref};
    else if (category == tast::Category::MutPlace) tiers = {ReceiverForm::RefMut, ReceiverForm::Ref};
    else tiers = {ReceiverForm::Ref};   // a temporary, or an immutable place

    for (ReceiverForm form : tiers) {
        std::vector<FunctionSymbol*> tier;
        for (FunctionSymbol* f : visible) {
            if (f->signature.receiver == form) tier.push_back(f);
        }
        if (tier.empty()) continue;
        const overload::Result r = pick_overload(ctx_.registry, tier, *args);
        if (r.outcome == overload::Outcome::NoMatch) continue;
        if (r.outcome == overload::Outcome::Ambiguous) {
            std::vector<diagnostics::Diagnostic> notes;
            for (const FunctionSymbol* f : r.tied) notes.push_back(ctx_.note_at(*f, "could be " + detail::signature_text(*f)));
            ctx_.error(*unit_, call.span, "the call to `" + name + "` is ambiguous for " + describe_args(*args) + "; add a suffix or a cast to one argument", std::move(notes));
            return std::nullopt;
        }
        Expr receiver;
        if (form == ReceiverForm::Value) {
            receiver = read_base();
        } else {
            const bool mut = form == ReceiverForm::RefMut;
            const Type* ref_type = ctx_.registry.ref(mut, value_type);
            if (via_ref) {
                std::optional<Expr> passed = coerced(*unit_, Checked::concrete(base->take_node()), ref_type, base_span);
                if (!passed) return std::nullopt;
                receiver = std::move(*passed);
            } else {
                receiver = tast::make<tast::AddrOf>(base_span, ref_type, base->take_node(), mut, /*is_ref=*/true);
            }
        }
        return finish_call(call, name, *r.chosen, std::move(*args), std::move(receiver));
    }
    report_no_match(call, name, visible, *args, true);
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// $volatile_read / $volatile_write
// ---------------------------------------------------------------------------

inline std::optional<Checked> BodyChecker::call_intrinsic(const ast::CallExpr& call, const IntrinsicInfo& info) {
    std::optional<std::vector<Arg>> args = check_arguments(call);
    if (!args) return std::nullopt;
    const bool write = info.id == Intrinsic::VolatileWrite;
    if (args->size() != (write ? 2u : 1u)) {
        ctx_.error(*unit_, call.span, "`$" + std::string(info.name) + "` is written " + std::string(info.shape));
        return std::nullopt;
    }
    Arg& p = (*args)[0];
    if (p.value.is_pending() && !is_nulltype(p.value.type())) {
        ctx_.error(*unit_, p.span, "the first argument of `$" + std::string(info.name) + "` must be a raw pointer");
        return std::nullopt;
    }
    const VolatileResult v = volatile_access(ctx_.registry, info.id, p.value.type());
    switch (v.error) {
        case VolatileError::None: break;
        case VolatileError::NotAPointer:
            ctx_.error(*unit_, p.span, "`$" + std::string(info.name) + "` needs a raw pointer, not `" + ty(p.value.type()) + "`");
            return std::nullopt;
        case VolatileError::OpaquePointer:
            ctx_.error(*unit_, p.span, "cannot access memory through `" + ty(p.value.type()) + "`; cast it to a pointer to a numeric type");
            return std::nullopt;
        case VolatileError::NotNumeric:
            ctx_.error(*unit_, p.span, "volatile access works on numeric types only, not through `" + ty(p.value.type()) + "`");
            return std::nullopt;
        case VolatileError::NeedsMutPointer:
            ctx_.error(*unit_, p.span, "`$volatile_write` needs a `*mut` pointer, not `" + ty(p.value.type()) + "`");
            return std::nullopt;
    }
    if (is_error(v.value_type)) return std::nullopt;
    require_unsafe(call.span, write ? "volatile write" : "volatile read");
    std::optional<Expr> ptr = coerced(*unit_, std::move(p.value), p.value.type(), p.span);
    if (!ptr) return std::nullopt;
    if (!write) return Checked::concrete(tast::make<tast::VolatileRead>(call.span, v.value_type, std::move(*ptr)));
    std::optional<Expr> value = coerced(*unit_, std::move((*args)[1].value), v.value_type, (*args)[1].span);
    if (!value) return std::nullopt;
    return Checked::concrete(tast::make<tast::VolatileWrite>(call.span, v.result_type, std::move(*ptr), std::move(*value)));
}

// ---------------------------------------------------------------------------
// Pointer operators
// ---------------------------------------------------------------------------

inline std::optional<Checked> BodyChecker::arith_or_compare(const SourceUnit& unit, Op op, Checked l, Checked r, source::Span span,
                                                            const ast::BinaryExpr& e) {
    if (is_ptr(l.type()) || is_ptr(r.type())) return check_pointer_binary(unit, op, std::move(l), std::move(r), span);
    if (l.is_pending() && r.is_pending() && is_nulltype(l.type()) && is_nulltype(r.type())) {
        ctx_.error(unit, span, "`nullptr` compared with `nullptr` has no pointer type");
        return std::nullopt;
    }
    return ExprChecker::arith_or_compare(unit, op, std::move(l), std::move(r), span, e);
}

inline std::optional<Checked> BodyChecker::check_pointer_binary(const SourceUnit& unit, Op op, Checked l, Checked r, source::Span span) {
    const Type* bool_type = ctx_.registry.primitive(TypeKind::Bool);
    const Type* usize = ctx_.registry.primitive(TypeKind::Usize);
    const PtrType* lp = as_ptr(l.type());
    const PtrType* rp = as_ptr(r.type());

    if (op == Op::Add || op == Op::Sub) {
        if (!lp) {
            ctx_.error(unit, span, "pointer arithmetic is written `p + n` and `p - n`, pointer first");
            return std::nullopt;
        }
        if (is_void(lp->pointee())) {
            ctx_.error(unit, span, "arithmetic on `" + ty(l.type()) + "` has no element size; cast it to a typed pointer first");
            return std::nullopt;
        }
        if (const auto size = ctx_.layout.size_of(lp->pointee()); size && *size == 0) {
            ctx_.error(unit, span, "arithmetic on a pointer to a zero-sized type");
            return std::nullopt;
        }
        if (rp) {   // p - q
            if (op != Op::Sub) {
                ctx_.error(unit, span, "two pointers cannot be added");
                return std::nullopt;
            }
            if (lp->pointee() != rp->pointee()) {
                ctx_.error(unit, span, "the pointers point at different types: `" + ty(l.type()) + "` and `" + ty(r.type()) + "`");
                return std::nullopt;
            }
            const Type* common = common_type(ctx_.registry, l.type(), r.type());
            std::optional<Expr> a = coerced(unit, std::move(l), common, span);
            std::optional<Expr> b = coerced(unit, std::move(r), common, span);
            if (!a || !b) return std::nullopt;
            return Checked::concrete(tast::make<tast::Binary>(span, ctx_.registry.primitive(TypeKind::Isize), op, std::move(*a), std::move(*b)));
        }
        std::optional<Expr> n = r.is_pending() ? coerced(unit, std::move(r), usize, span) : coerced(unit, std::move(r), r.type(), span);
        if (!n) return std::nullopt;
        if ((*n)->type->kind != TypeKind::Usize && (*n)->type->kind != TypeKind::Isize) {
            ctx_.error(unit, span, "a pointer offset must be `usize` or `isize`, not `" + ty((*n)->type) + "`");
            return std::nullopt;
        }
        const Type* t = l.type();
        std::optional<Expr> a = coerced(unit, std::move(l), t, span);
        if (!a) return std::nullopt;
        return Checked::concrete(tast::make<tast::Binary>(span, t, op, std::move(*a), std::move(*n)));
    }
    if (!tast::is_comparison(op)) {
        ctx_.error(unit, span, "this operator cannot be applied to a pointer");
        return std::nullopt;
    }
    const bool ordering = op != Op::Eq && op != Op::Ne;
    if (ordering && (l.is_pending() || r.is_pending() || !lp || !rp)) {
        ctx_.error(unit, span, "pointers are ordered only against pointers of the same type");
        return std::nullopt;
    }
    if (ordering && lp->pointee() != rp->pointee()) {
        ctx_.error(unit, span, "only pointers to the same type are ordered: `" + ty(l.type()) + "` and `" + ty(r.type()) + "`");
        return std::nullopt;
    }
    const Type* common = l.is_pending() ? r.type() : r.is_pending() ? l.type() : common_type(ctx_.registry, l.type(), r.type());
    if (!common || !is_ptr(common)) {
        ctx_.error(unit, span, "cannot compare `" + ty(l.type()) + "` with `" + ty(r.type()) + "`");
        return std::nullopt;
    }
    std::optional<Expr> a = coerced(unit, std::move(l), common, span);
    std::optional<Expr> b = coerced(unit, std::move(r), common, span);
    if (!a || !b) return std::nullopt;
    return Checked::concrete(tast::make<tast::Binary>(span, bool_type, op, std::move(*a), std::move(*b)));
}

// ---------------------------------------------------------------------------
// The passes
// ---------------------------------------------------------------------------

inline void check_bodies(AnalysisContext& ctx) {
    if (!ctx.const_evaluator) install_constant_evaluator(ctx);
    auto& consts = *static_cast<ConstEvaluator*>(ctx.const_evaluator.get());
    BodyChecker checker(ctx, consts);
    for (FunctionSymbol* f : ctx.functions) checker.check_function(*f);
    // Unused-import warnings are only trustworthy when every use could be seen.
    if (!ctx.has_errors()) ctx.import_use_complete = true;
}

} // namespace xenon::semantic

