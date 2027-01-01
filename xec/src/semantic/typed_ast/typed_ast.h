#pragma once

// semantic/typed_ast/typed_ast.h
//
// The typed AST: what the program *does*, after analysis. Codegen reads this and
// nothing else, so it holds no AST pointers, no names to resolve, no scopes and
// no provisional types.
//
// Design rules
//   * One tree for the whole program. Modules are gone: every name is already a
//     pointer to a Local or a Function.
//   * Immutable. Every node is built with its final type and category; there is
//     no patching. (Literals are built late; see analyser/pending.h.)
//   * Everything implicit is explicit: conversions (Convert), reading a reference
//     (ReadRef), the borrowed receiver of a method call (AddrOf as args[0]),
//     the common type of an operator's operands (Convert on each operand), struct
//     literal fields in declaration order.
//   * Everything constant that has a name or an intrinsic is folded: constants,
//     `$sizeof`, `$max`, ... become Const. `$ct_if` leaves only its live branch.
//   * Depends only on types/. It does not include symbols/ or astlib; the
//     analyser keeps a side table from its symbols to these objects.
//
// Conventions
//   * A method's receiver is an ordinary first parameter (`self`) and first
//     argument. `&self` / `&mut self` receivers have reference type.
//   * A call that returns a reference has reference type like any other call;
//     where it is used as a place the checker wraps it in ReadRef.
//   * Evaluation order is left to right: operands, arguments, array and struct
//     literal elements. In Assign the place is evaluated before the value, and a
//     compound assignment evaluates its place once.
//   * Overflow, bounds, null and cast checks are not recorded in nodes; codegen
//     derives them from the node kind, the operand types and the build mode.

#include <cassert>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/source/span.h"
#include "semantic/types/const_value.h"
#include "semantic/types/conversions.h"
#include "semantic/types/types.h"

namespace xenon::semantic::tast {

// Owning pointer to a node. Always pointer-to-const: once a node exists, nothing
// can change it, and that holds for the whole subtree beneath it (every child is
// itself reached through an Own<const ...>). Nodes are built bottom-up, children
// first, so no mutable handle is ever needed. Function, Local and Program are the
// exception: they are builder shells the analyser fills in (see below).
template <class T>
using Own = std::unique_ptr<const T>;

// Value: a temporary. Place: denotes a memory location. MutPlace: a place that
// may be written, referenced with `$ref(mut ...)` or used as a `&mut self`
// receiver.
enum class Category : uint8_t { Value, Place, MutPlace };
constexpr bool is_place(Category c) { return c != Category::Value; }

struct Function;

// A `static` binding of an impl: one instance for the whole program. Owned by the
// Program; `initial` is its constant initial value.
struct Global {
    std::string name;                 // "geometry.%Point.count"
    const Type* type = nullptr;
    bool is_mutable = false;
    std::optional<ConstValue> initial;
    source::Span span{};
};

// A parameter or `let` binding, owned by its Function.
struct Local {
    uint32_t id = 0;   // index in Function::locals
    std::string name;
    const Type* type = nullptr;
    bool is_mutable = false;
    bool is_param = false;
    source::Span span{};
};

// ---------------------------------------------------------------------------
// Operators
// ---------------------------------------------------------------------------

enum class UnaryOp : uint8_t { Neg, BitNot, Not };
enum class BinaryOp : uint8_t {
    Add, Sub, Mul, Div, Shl, Shr, BitAnd, BitOr, BitXor,
    Eq, Ne, Lt, Le, Gt, Ge,
};
enum class LogicalOp : uint8_t { And, Or };   // short-circuit

constexpr std::string_view name_of(UnaryOp op) {
    switch (op) {
        case UnaryOp::Neg: return "neg";
        case UnaryOp::BitNot: return "bitnot";
        case UnaryOp::Not: return "not";
    }
    return "?";
}
constexpr std::string_view name_of(BinaryOp op) {
    switch (op) {
        case BinaryOp::Add: return "add";
        case BinaryOp::Sub: return "sub";
        case BinaryOp::Mul: return "mul";
        case BinaryOp::Div: return "div";
        case BinaryOp::Shl: return "shl";
        case BinaryOp::Shr: return "shr";
        case BinaryOp::BitAnd: return "bitand";
        case BinaryOp::BitOr: return "bitor";
        case BinaryOp::BitXor: return "bitxor";
        case BinaryOp::Eq: return "eq";
        case BinaryOp::Ne: return "ne";
        case BinaryOp::Lt: return "lt";
        case BinaryOp::Le: return "le";
        case BinaryOp::Gt: return "gt";
        case BinaryOp::Ge: return "ge";
    }
    return "?";
}
constexpr std::string_view symbol_of(BinaryOp op) {
    switch (op) {
        case BinaryOp::Add: return "+";
        case BinaryOp::Sub: return "-";
        case BinaryOp::Mul: return "*";
        case BinaryOp::Div: return "/";
        case BinaryOp::Shl: return "<<";
        case BinaryOp::Shr: return ">>";
        case BinaryOp::BitAnd: return "&";
        case BinaryOp::BitOr: return "|";
        case BinaryOp::BitXor: return "^";
        case BinaryOp::Eq: return "==";
        case BinaryOp::Ne: return "!=";
        case BinaryOp::Lt: return "<";
        case BinaryOp::Le: return "<=";
        case BinaryOp::Gt: return ">";
        case BinaryOp::Ge: return ">=";
    }
    return "?";
}
constexpr std::string_view name_of(LogicalOp op) { return op == LogicalOp::And ? "and" : "or"; }

constexpr bool is_comparison(BinaryOp op) {
    return op == BinaryOp::Eq || op == BinaryOp::Ne || op == BinaryOp::Lt || op == BinaryOp::Le ||
           op == BinaryOp::Gt || op == BinaryOp::Ge;
}

// ---------------------------------------------------------------------------
// Expressions
// ---------------------------------------------------------------------------

enum class ExprKind : uint8_t {
    Const, NullPtr, LocalRef, Convert, Cast, Unary, Binary, Logical, Cond, Call,
    Field, Index, AddrOf, ReadRef, Deref, ArrayLit, StructLit, VolatileRead, VolatileWrite,
    GlobalRef, StrLength,
};

struct Expr {
    const ExprKind kind;
    const Type* const type;     // concrete; void only for a call or a volatile write
    const Category category;
    const source::Span span;

    Expr(const Expr&) = delete;
    Expr& operator=(const Expr&) = delete;
    virtual ~Expr() = default;

protected:
    Expr(ExprKind k, const Type* t, Category c, source::Span s) : kind(k), type(t), category(c), span(s) {}
};
using ExprPtr = Own<Expr>;

// A constant of any type, including aggregates and pointers. Always a value.
struct Const final : Expr {
    static constexpr ExprKind kKind = ExprKind::Const;
    ConstValue value;
    Const(source::Span s, ConstValue v) : Expr(kKind, v.type(), Category::Value, s), value(std::move(v)) {}
};

// `nullptr` once it has a pointer type from context. The address is the target's
// null address, which codegen knows.
struct NullPtr final : Expr {
    static constexpr ExprKind kKind = ExprKind::NullPtr;
    NullPtr(source::Span s, const Type* pointer_type) : Expr(kKind, pointer_type, Category::Value, s) {}
};

struct LocalRef final : Expr {
    static constexpr ExprKind kKind = ExprKind::LocalRef;
    const Local* local;
    LocalRef(source::Span s, const Local* l)
        : Expr(kKind, l->type, l->is_mutable ? Category::MutPlace : Category::Place, s), local(l) {}
};

// An implicit conversion (`how` is what implicit_conversion reported).
struct Convert final : Expr {
    static constexpr ExprKind kKind = ExprKind::Convert;
    Conversion how;
    ExprPtr operand;
    Convert(source::Span s, const Type* to, Conversion c, ExprPtr op)
        : Expr(kKind, to, Category::Value, s), how(c), operand(std::move(op)) {}
};

// `$cast`, `$saturate`, `$truncate` or `$bitcast` on a non-constant operand.
struct Cast final : Expr {
    static constexpr ExprKind kKind = ExprKind::Cast;
    ExplicitCast cast;
    ExprPtr operand;
    Cast(source::Span s, const Type* to, ExplicitCast k, ExprPtr op)
        : Expr(kKind, to, Category::Value, s), cast(k), operand(std::move(op)) {}
};

struct Unary final : Expr {
    static constexpr ExprKind kKind = ExprKind::Unary;
    UnaryOp op;
    ExprPtr operand;
    Unary(source::Span s, const Type* t, UnaryOp o, ExprPtr e)
        : Expr(kKind, t, Category::Value, s), op(o), operand(std::move(e)) {}
};

// Operands are already converted: both have the common type, except for the
// shifts (see the draft), and pointer arithmetic (`p + n`, `p - q`).
// Comparisons have type bool.
struct Binary final : Expr {
    static constexpr ExprKind kKind = ExprKind::Binary;
    BinaryOp op;
    ExprPtr lhs, rhs;
    Binary(source::Span s, const Type* t, BinaryOp o, ExprPtr l, ExprPtr r)
        : Expr(kKind, t, Category::Value, s), op(o), lhs(std::move(l)), rhs(std::move(r)) {}
};

struct Logical final : Expr {
    static constexpr ExprKind kKind = ExprKind::Logical;
    LogicalOp op;
    ExprPtr lhs, rhs;
    Logical(source::Span s, const Type* bool_type, LogicalOp o, ExprPtr l, ExprPtr r)
        : Expr(kKind, bool_type, Category::Value, s), op(o), lhs(std::move(l)), rhs(std::move(r)) {}
};

// `c ? a : b`; only the selected branch is evaluated. Both branches have `t`.
struct Cond final : Expr {
    static constexpr ExprKind kKind = ExprKind::Cond;
    ExprPtr condition, then_expr, else_expr;
    Cond(source::Span s, const Type* t, ExprPtr c, ExprPtr a, ExprPtr b)
        : Expr(kKind, t, Category::Value, s), condition(std::move(c)), then_expr(std::move(a)),
          else_expr(std::move(b)) {}
};

// Arguments are already converted to the parameter types; for a method, args[0]
// is the receiver.
struct Call final : Expr {
    static constexpr ExprKind kKind = ExprKind::Call;
    const Function* callee;
    std::vector<ExprPtr> args;
    Call(source::Span s, const Type* result, const Function* f, std::vector<ExprPtr> a)
        : Expr(kKind, result, Category::Value, s), callee(f), args(std::move(a)) {}
};

// A field by index into StructType::fields(); a place if the base is.
struct Field final : Expr {
    static constexpr ExprKind kKind = ExprKind::Field;
    ExprPtr base;
    size_t index;
    Field(source::Span s, const Type* t, ExprPtr b, size_t i)
        : Expr(kKind, t, b->category, s), base(std::move(b)), index(i) {}
};

// `a[i]`. Array: bounds-checked, a place if the base is. `str`: bounds-checked, a
// `u8` value. Raw pointer: unchecked, needs `unsafe`, a place (mutable for
// `*mut`). The index is `usize` (or `isize` for pointers).
struct Index final : Expr {
    static constexpr ExprKind kKind = ExprKind::Index;
    ExprPtr base, index;
    Index(source::Span s, const Type* t, ExprPtr b, ExprPtr i)
        : Expr(kKind, t, category_for(*b), s), base(std::move(b)), index(std::move(i)) {}

private:
    static Category category_for(const Expr& b) {
        if (const PtrType* p = as_ptr(b.type)) return p->is_mut() ? Category::MutPlace : Category::Place;
        if (is_array(b.type)) return b.category;
        return Category::Value;   // str
    }
};

// `$ref(place)`, `$ref(mut place)`, `$ptr(place)`, `$ptr(mut place)`. The type is
// the matching &T / &mut T / *T / *mut T.
struct AddrOf final : Expr {
    static constexpr ExprKind kKind = ExprKind::AddrOf;
    ExprPtr place;
    bool is_mut;
    bool is_ref;   // true: `$ref`, false: `$ptr`
    AddrOf(source::Span s, const Type* t, ExprPtr p, bool mut, bool ref)
        : Expr(kKind, t, Category::Value, s), place(std::move(p)), is_mut(mut), is_ref(ref) {}
};

// Reads a reference: the place its referent occupies. Inserted wherever a `T` is
// expected and a `&T` / `&mut T` is given, and for field access, indexing and
// method calls through a reference.
struct ReadRef final : Expr {
    static constexpr ExprKind kKind = ExprKind::ReadRef;
    ExprPtr operand;
    ReadRef(source::Span s, const Type* referent, ExprPtr op)
        : Expr(kKind, referent, mutable_if(*op), s), operand(std::move(op)) {}

private:
    static Category mutable_if(const Expr& e) {
        const RefType* r = as_ref(e.type);
        return r && r->is_mut() ? Category::MutPlace : Category::Place;
    }
};

// `*p` on a raw pointer. Needs `unsafe`; null panics in every build mode.
struct Deref final : Expr {
    static constexpr ExprKind kKind = ExprKind::Deref;
    ExprPtr operand;
    Deref(source::Span s, const Type* pointee, ExprPtr op)
        : Expr(kKind, pointee, mutable_if(*op), s), operand(std::move(op)) {}

private:
    static Category mutable_if(const Expr& e) {
        const PtrType* p = as_ptr(e.type);
        return p && p->is_mut() ? Category::MutPlace : Category::Place;
    }
};

struct ArrayLit final : Expr {
    static constexpr ExprKind kKind = ExprKind::ArrayLit;
    std::vector<ExprPtr> elements;
    ArrayLit(source::Span s, const Type* array_type, std::vector<ExprPtr> e)
        : Expr(kKind, array_type, Category::Value, s), elements(std::move(e)) {}
};

// Every field exactly once, in declaration order (named and positional literals
// are both normalised to this).
struct StructLit final : Expr {
    static constexpr ExprKind kKind = ExprKind::StructLit;
    std::vector<ExprPtr> fields;
    StructLit(source::Span s, const Type* struct_type, std::vector<ExprPtr> f)
        : Expr(kKind, struct_type, Category::Value, s), fields(std::move(f)) {}
};

// A `static`: a place (mutable when declared `mut`).
struct GlobalRef final : Expr {
    static constexpr ExprKind kKind = ExprKind::GlobalRef;
    const Global* global;
    GlobalRef(source::Span s, const Global* g)
        : Expr(kKind, g->type, g->is_mutable ? Category::MutPlace : Category::Place, s), global(g) {}
};

// `s.length()` on a `str`: its length in bytes, a `usize` value.
struct StrLength final : Expr {
    static constexpr ExprKind kKind = ExprKind::StrLength;
    ExprPtr operand;   // the `str`
    StrLength(source::Span s, const Type* usize_type, ExprPtr op)
        : Expr(kKind, usize_type, Category::Value, s), operand(std::move(op)) {}
};

// `$volatile_read(p)` / `$volatile_write(p, v)`. Both need `unsafe`.
struct VolatileRead final : Expr {
    static constexpr ExprKind kKind = ExprKind::VolatileRead;
    ExprPtr pointer;
    VolatileRead(source::Span s, const Type* t, ExprPtr p)
        : Expr(kKind, t, Category::Value, s), pointer(std::move(p)) {}
};
struct VolatileWrite final : Expr {
    static constexpr ExprKind kKind = ExprKind::VolatileWrite;
    ExprPtr pointer, value;
    VolatileWrite(source::Span s, const Type* void_type, ExprPtr p, ExprPtr v)
        : Expr(kKind, void_type, Category::Value, s), pointer(std::move(p)), value(std::move(v)) {}
};

// ---------------------------------------------------------------------------
// Statements
// ---------------------------------------------------------------------------

enum class StmtKind : uint8_t { Block, Let, Assign, ExprStmt, If, While, DoWhile, Return, Break, Continue };

struct Stmt {
    const StmtKind kind;
    const source::Span span;

    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
    virtual ~Stmt() = default;

protected:
    Stmt(StmtKind k, source::Span s) : kind(k), span(s) {}
};
using StmtPtr = Own<Stmt>;

// An `unsafe` block is an ordinary block with the flag set.
struct Block final : Stmt {
    static constexpr StmtKind kKind = StmtKind::Block;
    std::vector<StmtPtr> statements;
    bool is_unsafe;
    Block(source::Span s, std::vector<StmtPtr> st = {}, bool unsafe_block = false)
        : Stmt(kKind, s), statements(std::move(st)), is_unsafe(unsafe_block) {}
};
using BlockPtr = Own<Block>;

// Collects statements while a block is being checked, then produces the finished,
// immutable Block. The builder is the only mutable thing; the Block it makes is not.
class BlockBuilder {
public:
    explicit BlockBuilder(source::Span s, bool unsafe_block = false) : span_(s), unsafe_(unsafe_block) {}
    BlockBuilder& add(StmtPtr st) {
        statements_.push_back(std::move(st));
        return *this;
    }
    bool empty() const { return statements_.empty(); }
    BlockPtr finish() {
        return Own<Block>(new const Block(span_, std::move(statements_), unsafe_));
    }

private:
    source::Span span_;
    bool unsafe_;
    std::vector<StmtPtr> statements_;
};

// `init` is null for `let mut T :: x;`.
struct Let final : Stmt {
    static constexpr StmtKind kKind = StmtKind::Let;
    const Local* local;
    ExprPtr init;
    Let(source::Span s, const Local* l, ExprPtr i) : Stmt(kKind, s), local(l), init(std::move(i)) {}
};

// `place = value`, or with `compound` set `place op= value` (the place is
// evaluated once). `place` is a mutable place.
struct Assign final : Stmt {
    static constexpr StmtKind kKind = StmtKind::Assign;
    std::optional<BinaryOp> compound;
    ExprPtr place, value;
    Assign(source::Span s, std::optional<BinaryOp> op, ExprPtr p, ExprPtr v)
        : Stmt(kKind, s), compound(op), place(std::move(p)), value(std::move(v)) {}
};

// A call (or a volatile write) evaluated for its effect; the value is discarded.
struct ExprStmt final : Stmt {
    static constexpr StmtKind kKind = StmtKind::ExprStmt;
    ExprPtr expression;
    ExprStmt(source::Span s, ExprPtr e) : Stmt(kKind, s), expression(std::move(e)) {}
};

// `else_branch` is null, a Block, or another If (an `else if`).
struct If final : Stmt {
    static constexpr StmtKind kKind = StmtKind::If;
    ExprPtr condition;
    BlockPtr then_block;
    StmtPtr else_branch;
    If(source::Span s, ExprPtr c, BlockPtr t, StmtPtr e = nullptr)
        : Stmt(kKind, s), condition(std::move(c)), then_block(std::move(t)), else_branch(std::move(e)) {}
};

struct While final : Stmt {
    static constexpr StmtKind kKind = StmtKind::While;
    ExprPtr condition;
    BlockPtr body;
    While(source::Span s, ExprPtr c, BlockPtr b) : Stmt(kKind, s), condition(std::move(c)), body(std::move(b)) {}
};

// The body runs once before the condition is first tested.
struct DoWhile final : Stmt {
    static constexpr StmtKind kKind = StmtKind::DoWhile;
    BlockPtr body;
    ExprPtr condition;
    DoWhile(source::Span s, BlockPtr b, ExprPtr c) : Stmt(kKind, s), body(std::move(b)), condition(std::move(c)) {}
};

struct Return final : Stmt {
    static constexpr StmtKind kKind = StmtKind::Return;
    ExprPtr value;   // null in a void function
    Return(source::Span s, ExprPtr v = nullptr) : Stmt(kKind, s), value(std::move(v)) {}
};

struct Break final : Stmt {
    static constexpr StmtKind kKind = StmtKind::Break;
    explicit Break(source::Span s) : Stmt(kKind, s) {}
};
struct Continue final : Stmt {
    static constexpr StmtKind kKind = StmtKind::Continue;
    explicit Continue(source::Span s) : Stmt(kKind, s) {}
};

// Checked downcasts: nullptr if `n` is null or of another kind.
template <class T, class B>
const T* as(const B* n) {
    return n && n->kind == T::kKind ? static_cast<const T*>(n) : nullptr;
}

// The only way to create a node. Returns pointer-to-const, so a node never has a
// mutable owner, not even briefly.
template <class T, class... Args>
Own<T> make(Args&&... args) {
    return Own<T>(new const T(std::forward<Args>(args)...));
}


// ---------------------------------------------------------------------------
// Functions and the program
// ---------------------------------------------------------------------------

// A function or method. Shells are created for every function before any body is
// checked, so a Call can point at a function whose body is still being built.
struct Function {
    std::string module;                 // declaring module ("" = global scope)
    const Type* owner = nullptr;        // owning struct for impl members
    std::string name;
    ReceiverForm receiver = ReceiverForm::None;
    const Type* return_type = nullptr;  // void when omitted
    bool is_pub = false;
    bool is_extern = false;             // C ABI, no body
    std::string extern_symbol;          // $[link_name("...")], else the name
    bool is_noreturn = false;           // $[noreturn]
    source::Span span{};

    std::vector<std::unique_ptr<Local>> locals;     // owns parameters (first) and `let` bindings
    std::vector<Local*> params;         // in order; params[0] is the receiver if any
    BlockPtr body;                      // null for extern functions; set once with set_body()

    Function() = default;
    // Gives a function its body. Done once, after the body has been fully built.
    void set_body(BlockPtr b) { body = std::move(b); }

    Function(const Function&) = delete;
    Function& operator=(const Function&) = delete;

    Local* add_local(std::string local_name, const Type* type, bool is_mutable, bool is_param,
                     source::Span span_of_decl = {}) {
        auto local = std::make_unique<Local>();
        local->id = static_cast<uint32_t>(locals.size());
        local->name = std::move(local_name);
        local->type = type;
        local->is_mutable = is_mutable;
        local->is_param = is_param;
        local->span = span_of_decl;
        Local* raw = local.get();
        locals.push_back(std::move(local));
        if (is_param) params.push_back(raw);
        return raw;
    }

    // "geometry.%Point.length", "main.add", or just "helper" in the global scope.
    std::string display_name() const {
        std::string prefix;
        if (owner) prefix = to_string(owner, true) + ".";
        else if (!module.empty()) prefix = module + ".";
        return prefix + name;
    }
};

struct Program {
    std::vector<std::unique_ptr<Function>> functions;
    std::vector<std::unique_ptr<Global>> globals;
    const Function* entry = nullptr;   // the function the environment's entry calls

    Global* add_global(std::unique_ptr<Global> g) {
        globals.push_back(std::move(g));
        return globals.back().get();
    }
    Function* add_function(std::unique_ptr<Function> f) {
        functions.push_back(std::move(f));
        return functions.back().get();
    }
};

} // namespace xenon::semantic::tast
