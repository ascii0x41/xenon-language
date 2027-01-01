#pragma once

// semantic/typed_ast/dump.h
//
// A deterministic text form of the typed AST, for golden tests. Expressions are
// one-line s-expressions `(kind:type children...)`; statements are indented
// lines. Types print module-qualified, so two `%Point`s never look alike.
//
//   func main.add(a:u8, b:u8) -> u16
//     let total:u16 = (convert:u16 widening (add:u8 (local a:u8) (local b:u8)))
//     return (local total:u16)

#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

#include "semantic/typed_ast/typed_ast.h"

namespace xenon::semantic::tast {

namespace detail {

inline std::string type_name(const Type* t) { return to_string(t, true); }

inline std::string format_float(TypeKind kind, uint64_t bits) {
    if (float_bits_are_nan(kind, bits)) {
        char buf[40];
        std::snprintf(buf, sizeof buf, "nan(0x%llx)", static_cast<unsigned long long>(bits));
        return buf;
    }
    const double d = float_bits_to_double(kind, bits);
    if (d == std::numeric_limits<double>::infinity()) return "inf";
    if (d == -std::numeric_limits<double>::infinity()) return "-inf";
    char buf[48];
    std::snprintf(buf, sizeof buf, kind == TypeKind::F32 ? "%.9g" : "%.17g", d);
    std::string s = buf;
    if (std::signbit(d) && s[0] != '-') s.insert(s.begin(), '-');
    return s;
}

inline std::string format_str(const std::string& bytes) {
    std::string out = "\"";
    for (unsigned char c : bytes) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            default:
                if (c < 0x20 || c >= 0x7F) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\x%02X", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out + "\"";
}

inline std::string format_value(const ConstValue& v) {
    const Type* t = v.type();
    if (v.is_bool()) return v.as_bool() ? "true" : "false";
    if (v.is_integer()) return (v.as_integer().negative ? "-" : "") + std::to_string(v.as_integer().magnitude);
    if (v.is_float()) return format_float(t->kind, v.as_float_bits());
    if (v.is_code_point()) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "U+%04X", v.as_code_point());
        return buf;
    }
    if (v.is_str()) return format_str(v.as_str());
    if (v.is_pointer()) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "ptr(0x%llx)", static_cast<unsigned long long>(v.as_address()));
        return buf;
    }
    std::string out = is_array(t) ? "[" : "{";
    bool first = true;
    for (const ConstValue& e : v.as_aggregate()) {
        if (!first) out += ", ";
        first = false;
        out += format_value(e) + ":" + type_name(e.type());
    }
    return out + (is_array(t) ? "]" : "}");
}

class Dumper {
public:
    std::string out;

    void program(const Program& p) {
        for (const auto& f : p.functions) function(*f);
    }

    void function(const Function& f) {
        out += "func " + f.display_name() + "(";
        for (size_t i = 0; i < f.params.size(); ++i) {
            if (i) out += ", ";
            out += (f.params[i]->is_mutable ? "mut " : "") + f.params[i]->name + ":" + type_name(f.params[i]->type);
        }
        out += ") -> " + type_name(f.return_type);
        if (f.is_extern) out += " extern \"" + (f.extern_symbol.empty() ? f.name : f.extern_symbol) + "\"";
        if (f.is_noreturn) out += " noreturn";
        out += "\n";
        if (f.body) block_contents(*f.body, 1);
    }

    std::string expr(const Expr& e) {
        const std::string t = type_name(e.type);
        auto head = [&](std::string_view name) { return "(" + std::string(name) + ":" + t; };
        switch (e.kind) {
            case ExprKind::Const: return "(const " + format_value(static_cast<const Const&>(e).value) + ":" + t + ")";
            case ExprKind::NullPtr: return head("nullptr") + ")";
            case ExprKind::LocalRef: {
                const Local& l = *static_cast<const LocalRef&>(e).local;
                return "(local " + l.name + ":" + t + ")";
            }
            case ExprKind::Convert: {
                const auto& c = static_cast<const Convert&>(e);
                const char* how = c.how.kind == ConversionKind::Widening ? "widening"
                                : c.how.kind == ConversionKind::Exact ? "exact" : "other";
                return head("convert") + " " + how + " " + expr(*c.operand) + ")";
            }
            case ExprKind::Cast: {
                const auto& c = static_cast<const Cast&>(e);
                const char* names[] = {"cast", "saturate", "truncate", "bitcast"};
                return head(names[static_cast<int>(c.cast)]) + " " + expr(*c.operand) + ")";
            }
            case ExprKind::Unary: {
                const auto& u = static_cast<const Unary&>(e);
                return head(name_of(u.op)) + " " + expr(*u.operand) + ")";
            }
            case ExprKind::Binary: {
                const auto& b = static_cast<const Binary&>(e);
                return head(name_of(b.op)) + " " + expr(*b.lhs) + " " + expr(*b.rhs) + ")";
            }
            case ExprKind::Logical: {
                const auto& l = static_cast<const Logical&>(e);
                return head(name_of(l.op)) + " " + expr(*l.lhs) + " " + expr(*l.rhs) + ")";
            }
            case ExprKind::Cond: {
                const auto& c = static_cast<const Cond&>(e);
                return head("cond") + " " + expr(*c.condition) + " " + expr(*c.then_expr) + " " +
                       expr(*c.else_expr) + ")";
            }
            case ExprKind::Call: {
                const auto& c = static_cast<const Call&>(e);
                std::string s = head("call") + " " + c.callee->display_name();
                for (const auto& a : c.args) s += " " + expr(*a);
                return s + ")";
            }
            case ExprKind::Field: {
                const auto& f = static_cast<const Field&>(e);
                const StructType* st = as_struct(f.base->type);
                const std::string name = st && f.index < st->fields().size() ? st->fields()[f.index].name
                                                                             : "#" + std::to_string(f.index);
                return head("field") + " " + expr(*f.base) + " " + name + ")";
            }
            case ExprKind::Index: {
                const auto& i = static_cast<const Index&>(e);
                return head("index") + " " + expr(*i.base) + " " + expr(*i.index) + ")";
            }
            case ExprKind::AddrOf: {
                const auto& a = static_cast<const AddrOf&>(e);
                std::string name = a.is_ref ? "ref" : "ptr";
                if (a.is_mut) name += "-mut";
                return head(name) + " " + expr(*a.place) + ")";
            }
            case ExprKind::GlobalRef: return head("global") + " " + static_cast<const GlobalRef&>(e).global->name + ")";
            case ExprKind::StrLength: return head("str-length") + " " + expr(*static_cast<const StrLength&>(e).operand) + ")";
            case ExprKind::ReadRef: return head("read") + " " + expr(*static_cast<const ReadRef&>(e).operand) + ")";
            case ExprKind::Deref: return head("deref") + " " + expr(*static_cast<const Deref&>(e).operand) + ")";
            case ExprKind::ArrayLit: {
                std::string s = head("array");
                for (const auto& x : static_cast<const ArrayLit&>(e).elements) s += " " + expr(*x);
                return s + ")";
            }
            case ExprKind::StructLit: {
                std::string s = head("struct");
                for (const auto& x : static_cast<const StructLit&>(e).fields) s += " " + expr(*x);
                return s + ")";
            }
            case ExprKind::VolatileRead:
                return head("volatile-read") + " " + expr(*static_cast<const VolatileRead&>(e).pointer) + ")";
            case ExprKind::VolatileWrite: {
                const auto& w = static_cast<const VolatileWrite&>(e);
                return head("volatile-write") + " " + expr(*w.pointer) + " " + expr(*w.value) + ")";
            }
        }
        return "(?)";
    }

    void stmt(const Stmt& s, int depth) {
        switch (s.kind) {
            case StmtKind::Block: {
                const auto& b = static_cast<const Block&>(s);
                line(depth, b.is_unsafe ? "unsafe" : "block");
                block_contents(b, depth + 1);
                break;
            }
            case StmtKind::Let: {
                const auto& l = static_cast<const Let&>(s);
                std::string text = std::string("let ") + (l.local->is_mutable ? "mut " : "") + l.local->name + ":" +
                                   type_name(l.local->type);
                if (l.init) text += " = " + expr(*l.init);
                line(depth, text);
                break;
            }
            case StmtKind::Assign: {
                const auto& a = static_cast<const Assign&>(s);
                const std::string op = a.compound ? std::string(symbol_of(*a.compound)) + "=" : "=";
                line(depth, "assign " + expr(*a.place) + " " + op + " " + expr(*a.value));
                break;
            }
            case StmtKind::ExprStmt:
                line(depth, "expr " + expr(*static_cast<const ExprStmt&>(s).expression));
                break;
            case StmtKind::If: {
                const auto& i = static_cast<const If&>(s);
                line(depth, "if " + expr(*i.condition));
                line(depth + 1, "then");
                block_contents(*i.then_block, depth + 2);
                if (i.else_branch) {
                    line(depth + 1, "else");
                    if (i.else_branch->kind == StmtKind::Block) {
                        block_contents(static_cast<const Block&>(*i.else_branch), depth + 2);
                    } else {
                        stmt(*i.else_branch, depth + 2);
                    }
                }
                break;
            }
            case StmtKind::While: {
                const auto& w = static_cast<const While&>(s);
                line(depth, "while " + expr(*w.condition));
                block_contents(*w.body, depth + 1);
                break;
            }
            case StmtKind::DoWhile: {
                const auto& d = static_cast<const DoWhile&>(s);
                line(depth, "do");
                block_contents(*d.body, depth + 1);
                line(depth, "while " + expr(*d.condition));
                break;
            }
            case StmtKind::Return: {
                const auto& r = static_cast<const Return&>(s);
                line(depth, r.value ? "return " + expr(*r.value) : "return");
                break;
            }
            case StmtKind::Break: line(depth, "break"); break;
            case StmtKind::Continue: line(depth, "continue"); break;
        }
    }

    void block_contents(const Block& b, int depth) {
        for (const auto& s : b.statements) stmt(*s, depth);
    }

private:
    void line(int depth, const std::string& text) {
        out.append(static_cast<size_t>(depth) * 2, ' ');
        out += text;
        out += '\n';
    }
};

} // namespace detail

inline std::string dump(const Expr& e) { return detail::Dumper{}.expr(e); }
inline std::string dump(const Function& f) {
    detail::Dumper d;
    d.function(f);
    return d.out;
}
inline std::string dump(const Program& p) {
    detail::Dumper d;
    d.program(p);
    return d.out;
}

} // namespace xenon::semantic::tast
