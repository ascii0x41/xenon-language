#pragma once

// semantic/typed_ast/verify.h
//
// Checks that a typed AST is internally consistent. It is a safety net for the
// analyser, not a diagnostic pass: nothing here is reported to the programmer,
// and a failure means the analyser built a wrong tree. Run it in debug builds and
// in tests after analysis succeeds.
//
// It checks that
//   * every expression has a concrete, sized type (void only for a call or a
//     volatile write); no Error and no provisional literal type survives
//   * every conversion, cast and operator matches the type rules, and operands
//     already have the types the node requires (conversions are explicit)
//   * calls match their callee's parameters exactly
//   * places are places, writes target mutable places
//   * `unsafe`-only operations sit inside an unsafe block
//   * statements are well-formed (bool conditions, matching return types, break
//     and continue inside loops, extern functions without bodies)

#include <string>
#include <unordered_set>
#include <vector>

#include "semantic/typed_ast/typed_ast.h"

namespace xenon::semantic::tast {

struct VerifyIssue {
    std::string function;
    std::string message;
    source::Span span{};
};

namespace detail {

class Verifier {
public:
    std::vector<VerifyIssue> issues;

    void program(const Program& p) {
        for (const auto& f : p.functions) function(*f);
    }

    void function(const Function& f) {
        fn_ = &f;
        locals_.clear();
        for (const auto& l : f.locals) locals_.insert(l.get());
        loop_depth_ = 0;
        unsafe_depth_ = 0;

        if (!f.return_type) problem(f.span, "function has no return type");
        if (f.is_extern && f.body) problem(f.span, "extern function has a body");
        if (!f.is_extern && !f.body) problem(f.span, "function has no body");
        if (f.receiver != ReceiverForm::None) receiver(f);
        for (const Local* p : f.params) {
            if (!p || !p->is_param || !p->type || !is_sized(p->type)) problem(f.span, "invalid parameter");
        }
        if (f.body) block(*f.body);
    }

private:
    const Function* fn_ = nullptr;
    std::unordered_set<const Local*> locals_;
    int loop_depth_ = 0;
    int unsafe_depth_ = 0;

    void problem(source::Span span, std::string message) {
        issues.push_back({fn_ ? fn_->display_name() : std::string(), std::move(message), span});
    }

    void receiver(const Function& f) {
        if (f.params.empty() || !f.owner) { problem(f.span, "method without a receiver parameter or owner"); return; }
        const Type* t = f.params[0]->type;
        switch (f.receiver) {
            case ReceiverForm::Value:
                if (t != f.owner) problem(f.span, "by-value receiver must have the owner type");
                break;
            case ReceiverForm::Ref:
            case ReceiverForm::RefMut: {
                const RefType* r = as_ref(t);
                if (!r || r->pointee() != f.owner || r->is_mut() != (f.receiver == ReceiverForm::RefMut)) {
                    problem(f.span, "reference receiver must be &Owner / &mut Owner");
                }
                break;
            }
            case ReceiverForm::None: break;
        }
    }

    static bool is_bool(const Type* t) { return t && t->kind == TypeKind::Bool; }
    static bool is_usize(const Type* t) { return t && t->kind == TypeKind::Usize; }
    static bool is_isize(const Type* t) { return t && t->kind == TypeKind::Isize; }

    // ----- expressions -----------------------------------------------------

    void need_unsafe(const Expr& e, const char* what) {
        if (unsafe_depth_ == 0) problem(e.span, std::string(what) + " outside an unsafe block");
    }

    bool child(const ExprPtr& c, source::Span at, const char* what) {
        if (!c) { problem(at, std::string("missing ") + what); return false; }
        expr(*c);
        return true;
    }

    void expr(const Expr& e) {
        const Type* t = e.type;
        if (!t) { problem(e.span, "expression without a type"); return; }
        if (is_error(t)) { problem(e.span, "Error type in the typed AST"); return; }
        if (is_literal(t)) { problem(e.span, "provisional literal type in the typed AST"); return; }
        if (is_void(t)) {
            if (e.kind != ExprKind::Call && e.kind != ExprKind::VolatileWrite) problem(e.span, "void expression");
        } else if (!is_sized(t)) {
            problem(e.span, "expression of unsized type " + to_string(t, true));
        }

        switch (e.kind) {
            case ExprKind::Const: {
                const auto& c = static_cast<const Const&>(e);
                if (c.value.type() != t) problem(e.span, "constant's value type differs from its node type");
                break;
            }
            case ExprKind::NullPtr:
                if (!is_ptr(t)) problem(e.span, "nullptr must have a pointer type");
                break;
            case ExprKind::LocalRef: {
                const auto& r = static_cast<const LocalRef&>(e);
                if (!locals_.count(r.local)) problem(e.span, "reference to a local of another function");
                break;
            }
            case ExprKind::Convert: {
                const auto& c = static_cast<const Convert&>(e);
                if (!child(c.operand, e.span, "operand")) break;
                const Conversion want = implicit_conversion(c.operand->type, t);
                if (!want.valid() || want.kind != c.how.kind || want.doublings != c.how.doublings ||
                    want.pointer_sized != c.how.pointer_sized || want.gives_up != c.how.gives_up) {
                    problem(e.span, "conversion does not match the implicit conversion list");
                }
                break;
            }
            case ExprKind::Cast: {
                const auto& c = static_cast<const Cast&>(e);
                if (!child(c.operand, e.span, "operand")) break;
                if (check_cast(c.cast, c.operand->type, t) != CastVerdict::Allowed) {
                    problem(e.span, "cast not accepted for this type pair");
                }
                break;
            }
            case ExprKind::Unary: unary(static_cast<const Unary&>(e)); break;
            case ExprKind::Binary: binary(static_cast<const Binary&>(e)); break;
            case ExprKind::Logical: {
                const auto& l = static_cast<const Logical&>(e);
                bool ok = child(l.lhs, e.span, "lhs");
                ok = child(l.rhs, e.span, "rhs") && ok;
                if (ok && (!is_bool(l.lhs->type) || !is_bool(l.rhs->type) || !is_bool(t))) {
                    problem(e.span, "logical operator needs bool operands and result");
                }
                break;
            }
            case ExprKind::Cond: {
                const auto& c = static_cast<const Cond&>(e);
                bool ok = child(c.condition, e.span, "condition");
                ok = child(c.then_expr, e.span, "then branch") && ok;
                ok = child(c.else_expr, e.span, "else branch") && ok;
                if (ok && (!is_bool(c.condition->type) || c.then_expr->type != t || c.else_expr->type != t)) {
                    problem(e.span, "?: needs a bool condition and both branches of the result type");
                }
                break;
            }
            case ExprKind::Call: call(static_cast<const Call&>(e)); break;
            case ExprKind::Field: field(static_cast<const Field&>(e)); break;
            case ExprKind::Index: index(static_cast<const Index&>(e)); break;
            case ExprKind::AddrOf: {
                const auto& a = static_cast<const AddrOf&>(e);
                if (!child(a.place, e.span, "place")) break;
                const Type* pointee = nullptr;
                bool mut = false;
                if (a.is_ref) {
                    if (const RefType* r = as_ref(t)) { pointee = r->pointee(); mut = r->is_mut(); }
                } else if (const PtrType* p = as_ptr(t)) {
                    pointee = p->pointee();
                    mut = p->is_mut();
                }
                if (!pointee || pointee != a.place->type || mut != a.is_mut) {
                    problem(e.span, "$ref/$ptr result type does not match its place");
                }
                // A temporary method receiver is borrowed immutably (`make().show()` with
                // `&self`); the code generator keeps it alive to the end of the statement.
                if (!is_place(a.place->category) && !(a.is_ref && !a.is_mut)) problem(e.span, "$ref/$ptr of a non-place");
                else if (is_place(a.place->category) && a.is_mut && a.place->category != Category::MutPlace) problem(e.span, "mutable $ref/$ptr of an immutable place");
                break;
            }
            case ExprKind::ReadRef: {
                const auto& r = static_cast<const ReadRef&>(e);
                if (!child(r.operand, e.span, "operand")) break;
                const RefType* rt = as_ref(r.operand->type);
                if (!rt || rt->pointee() != t) problem(e.span, "ReadRef needs a reference to its own type");
                break;
            }
            case ExprKind::GlobalRef: {
                const auto& g = static_cast<const GlobalRef&>(e);
                if (!g.global || g.global->type != t) problem(e.span, "GlobalRef type differs from its static's type");
                break;
            }
            case ExprKind::StrLength: {
                const auto& l = static_cast<const StrLength&>(e);
                if (!child(l.operand, e.span, "operand")) break;
                if (l.operand->type->kind != TypeKind::Str || t->kind != TypeKind::Usize) problem(e.span, "StrLength needs a `str` and gives `usize`");
                break;
            }
            case ExprKind::Deref: {
                const auto& d = static_cast<const Deref&>(e);
                need_unsafe(e, "raw-pointer dereference");
                if (!child(d.operand, e.span, "operand")) break;
                const PtrType* pt = as_ptr(d.operand->type);
                if (!pt || is_void(pt->pointee()) || pt->pointee() != t) {
                    problem(e.span, "Deref needs a non-void raw pointer to its own type");
                }
                break;
            }
            case ExprKind::ArrayLit: {
                const auto& a = static_cast<const ArrayLit&>(e);
                const ArrayType* at = as_array(t);
                if (!at || a.elements.size() != at->length()) { problem(e.span, "array literal length mismatch"); break; }
                for (const auto& x : a.elements) {
                    if (child(x, e.span, "element") && x->type != at->element()) problem(x->span, "array element type mismatch");
                }
                break;
            }
            case ExprKind::StructLit: {
                const auto& s = static_cast<const StructLit&>(e);
                const StructType* st = as_struct(t);
                if (!st || !st->is_complete() || s.fields.size() != st->fields().size()) {
                    problem(e.span, "struct literal must give every field once");
                    break;
                }
                for (size_t i = 0; i < s.fields.size(); ++i) {
                    if (child(s.fields[i], e.span, "field") && s.fields[i]->type != st->fields()[i].type) {
                        problem(s.fields[i]->span, "struct field value type mismatch");
                    }
                }
                break;
            }
            case ExprKind::VolatileRead: {
                const auto& v = static_cast<const VolatileRead&>(e);
                need_unsafe(e, "volatile read");
                if (!child(v.pointer, e.span, "pointer")) break;
                const PtrType* pt = as_ptr(v.pointer->type);
                if (!pt || pt->pointee() != t || !is_numeric(t)) problem(e.span, "volatile read needs a pointer to a numeric type");
                break;
            }
            case ExprKind::VolatileWrite: {
                const auto& v = static_cast<const VolatileWrite&>(e);
                need_unsafe(e, "volatile write");
                bool ok = child(v.pointer, e.span, "pointer");
                ok = child(v.value, e.span, "value") && ok;
                if (!ok) break;
                const PtrType* pt = as_ptr(v.pointer->type);
                if (!pt || !pt->is_mut() || pt->pointee() != v.value->type || !is_numeric(v.value->type)) {
                    problem(e.span, "volatile write needs a *mut pointer and a value of its numeric pointee type");
                }
                break;
            }
        }
    }

    void unary(const Unary& u) {
        if (!child(u.operand, u.span, "operand")) return;
        const Type* t = u.type;
        const Type* o = u.operand->type;
        bool ok = o == t;
        switch (u.op) {
            case UnaryOp::Neg: ok = ok && (is_signed_integer(t) || is_float(t)); break;
            case UnaryOp::BitNot: ok = ok && is_integer(t); break;
            case UnaryOp::Not: ok = ok && is_bool(t); break;
        }
        if (!ok) problem(u.span, "unary operator does not match its operand and result types");
    }

    void binary(const Binary& b) {
        bool ok = child(b.lhs, b.span, "lhs");
        ok = child(b.rhs, b.span, "rhs") && ok;
        if (!ok) return;
        const Type* l = b.lhs->type;
        const Type* r = b.rhs->type;
        const Type* t = b.type;
        bool valid = false;
        switch (b.op) {
            case BinaryOp::Add:
            case BinaryOp::Sub:
                if (is_ptr(l)) {   // pointer arithmetic
                    valid = ((is_usize(r) || is_isize(r)) && t == l) ||
                            (b.op == BinaryOp::Sub && r == l && is_isize(t));
                } else {
                    valid = l == r && r == t && is_numeric(t);
                }
                break;
            case BinaryOp::Mul:
            case BinaryOp::Div: valid = l == r && r == t && is_numeric(t); break;
            case BinaryOp::Shl:
            case BinaryOp::Shr: valid = l == t && is_integer(t) && is_integer(r); break;
            case BinaryOp::BitAnd:
            case BinaryOp::BitOr:
            case BinaryOp::BitXor: valid = l == r && r == t && is_integer(t); break;
            case BinaryOp::Eq:
            case BinaryOp::Ne: valid = is_bool(t) && l == r && (is_numeric(l) || is_ptr(l) || l->kind == TypeKind::Char ||
                                                              l->kind == TypeKind::Rune || is_bool(l) || l->kind == TypeKind::Str); break;
            case BinaryOp::Lt:
            case BinaryOp::Le:
            case BinaryOp::Gt:
            case BinaryOp::Ge: valid = is_bool(t) && l == r && (is_numeric(l) || is_ptr(l) || l->kind == TypeKind::Char ||
                                                              l->kind == TypeKind::Rune); break;
        }
        if (!valid) problem(b.span, "binary operator does not match its operand and result types");
    }

    void call(const Call& c) {
        if (!c.callee) { problem(c.span, "call without a callee"); return; }
        const Function& f = *c.callee;
        if (f.is_extern) need_unsafe(c, "call to an extern function");
        if (c.type != f.return_type) problem(c.span, "call type differs from the callee's return type");
        if (c.args.size() != f.params.size()) {
            problem(c.span, "argument count differs from the callee's parameter count");
            for (const auto& a : c.args) if (a) expr(*a);
            return;
        }
        for (size_t i = 0; i < c.args.size(); ++i) {
            if (!child(c.args[i], c.span, "argument")) continue;
            if (c.args[i]->type != f.params[i]->type) problem(c.args[i]->span, "argument type differs from the parameter type");
        }
    }

    void field(const Field& f) {
        if (!child(f.base, f.span, "base")) return;
        const StructType* st = as_struct(f.base->type);
        if (!st || !st->is_complete() || f.index >= st->fields().size()) { problem(f.span, "field access on a non-struct or a bad index"); return; }
        if (st->fields()[f.index].type != f.type) problem(f.span, "field type mismatch");
    }

    void index(const Index& i) {
        bool ok = child(i.base, i.span, "base");
        ok = child(i.index, i.span, "index") && ok;
        if (!ok) return;
        const Type* b = i.base->type;
        const Type* it = i.index->type;
        if (const ArrayType* a = as_array(b)) {
            if (!is_usize(it) || i.type != a->element()) problem(i.span, "array index must be usize and yield the element type");
        } else if (b->kind == TypeKind::Str) {
            if (!is_usize(it) || i.type->kind != TypeKind::U8) problem(i.span, "str index must be usize and yield u8");
        } else if (const PtrType* p = as_ptr(b)) {
            need_unsafe(i, "raw-pointer indexing");
            if (!(is_usize(it) || is_isize(it)) || is_void(p->pointee()) || i.type != p->pointee()) {
                problem(i.span, "pointer index must be usize/isize on a non-void pointer");
            }
        } else {
            problem(i.span, "cannot index this type");
        }
    }

    // ----- statements ----------------------------------------------------------

    void cond(const ExprPtr& c, source::Span at) {
        if (child(c, at, "condition") && !is_bool(c->type)) problem(at, "condition must be bool");
    }

    void block(const Block& b) {
        if (b.is_unsafe) ++unsafe_depth_;
        for (const auto& s : b.statements) {
            if (s) stmt(*s); else problem(b.span, "null statement");
        }
        if (b.is_unsafe) --unsafe_depth_;
    }

    void loop_body(const Block& b) {
        ++loop_depth_;
        block(b);
        --loop_depth_;
    }

    void stmt(const Stmt& s) {
        switch (s.kind) {
            case StmtKind::Block: block(static_cast<const Block&>(s)); break;
            case StmtKind::Let: {
                const auto& l = static_cast<const Let&>(s);
                if (!l.local || !locals_.count(l.local) || l.local->is_param) { problem(s.span, "let of an unknown or parameter local"); break; }
                if (!is_sized(l.local->type)) problem(s.span, "local of unsized type");
                if (l.init) {
                    expr(*l.init);
                    if (l.init->type != l.local->type) problem(s.span, "initialiser type differs from the local's type");
                } else if (!l.local->is_mutable) {
                    problem(s.span, "binding without an initialiser must be mut");
                }
                break;
            }
            case StmtKind::Assign: {
                const auto& a = static_cast<const Assign&>(s);
                bool ok = child(a.place, s.span, "place");
                ok = child(a.value, s.span, "value") && ok;
                if (!ok) break;
                if (a.place->category != Category::MutPlace) problem(s.span, "assignment to a non-mutable place");
                const Type* p = a.place->type;
                const Type* v = a.value->type;
                bool valid = true;
                if (!a.compound) {
                    valid = p == v;
                } else if (is_ptr(p)) {
                    valid = (*a.compound == BinaryOp::Add || *a.compound == BinaryOp::Sub) && (is_usize(v) || is_isize(v));
                } else if (*a.compound == BinaryOp::Shl || *a.compound == BinaryOp::Shr) {
                    valid = is_integer(p) && is_integer(v);
                } else if (is_comparison(*a.compound)) {
                    valid = false;
                } else {
                    valid = p == v && is_numeric(p);
                }
                if (!valid) problem(s.span, "assignment operand types do not match");
                break;
            }
            case StmtKind::ExprStmt: {
                const auto& e = static_cast<const ExprStmt&>(s);
                if (!child(e.expression, s.span, "expression")) break;
                if (e.expression->kind != ExprKind::Call && e.expression->kind != ExprKind::VolatileWrite) {
                    problem(s.span, "expression statement must be a call");
                }
                break;
            }
            case StmtKind::If: {
                const auto& i = static_cast<const If&>(s);
                cond(i.condition, s.span);
                if (i.then_block) block(*i.then_block); else problem(s.span, "if without a then block");
                if (i.else_branch) stmt(*i.else_branch);
                break;
            }
            case StmtKind::While: {
                const auto& w = static_cast<const While&>(s);
                cond(w.condition, s.span);
                if (w.body) loop_body(*w.body); else problem(s.span, "while without a body");
                break;
            }
            case StmtKind::DoWhile: {
                const auto& d = static_cast<const DoWhile&>(s);
                if (d.body) loop_body(*d.body); else problem(s.span, "do-while without a body");
                cond(d.condition, s.span);
                break;
            }
            case StmtKind::Return: {
                const auto& r = static_cast<const Return&>(s);
                if (fn_->is_noreturn) problem(s.span, "return in a noreturn function");
                if (r.value) {
                    expr(*r.value);
                    if (is_void(fn_->return_type)) problem(s.span, "return with a value in a void function");
                    else if (r.value->type != fn_->return_type) problem(s.span, "return value type differs from the return type");
                } else if (!is_void(fn_->return_type)) {
                    problem(s.span, "return without a value in a non-void function");
                }
                break;
            }
            case StmtKind::Break:
            case StmtKind::Continue:
                if (loop_depth_ == 0) problem(s.span, "break/continue outside a loop");
                break;
        }
    }
};

} // namespace detail

// All problems found; empty means the tree is consistent.
inline std::vector<VerifyIssue> verify(const Program& program) {
    detail::Verifier v;
    v.program(program);
    return std::move(v.issues);
}
inline std::vector<VerifyIssue> verify(const Function& function) {
    detail::Verifier v;
    v.function(function);
    return std::move(v.issues);
}

} // namespace xenon::semantic::tast
