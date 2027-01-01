#pragma once

// semantic/analyser/type_resolver.h
//
// Turns a written type (`[4]&mut %Particle`, `geometry.%Point`, `*void`) into a
// Type, reporting what is wrong with it. Failure yields the Error type, which
// absorbs further complaints, so one bad name produces one diagnostic.
//
// Name resolution for type paths lives here too, because it is the first thing
// that needs it; expression paths will reuse resolve_module_path().
//
// Type paths. Every segment but the last names a module and is written as plain
// identifiers (`a.b`); the last is `%Name`. Unqualified, `%Name` is looked up
// through the scopes, then the global scope; imported modules are never searched.
// Qualified, the whole module prefix must be an imported module, and the item must
// be `pub` there. Because every segment before the `%Type` belongs to the module
// path, a type path has no `a.b` ambiguity; the longest-prefix rule only matters
// for expression paths.

#include <string>
#include <string_view>
#include <vector>

#include "semantic/analyser/context.h"

namespace xenon::semantic {

// Where void is allowed: a function result, or the pointee of a pointer or
// reference (`&void` is then rejected by the registry with its own message).
enum class TypeUse : uint8_t { Value, Return, Pointee };

inline TypeKind type_kind_of(ast::BuiltinTypeKind kind) {
    using B = ast::BuiltinTypeKind;
    switch (kind) {
        case B::Str: return TypeKind::Str;
        case B::U8: return TypeKind::U8;
        case B::U16: return TypeKind::U16;
        case B::U32: return TypeKind::U32;
        case B::U64: return TypeKind::U64;
        case B::Usize: return TypeKind::Usize;
        case B::I8: return TypeKind::I8;
        case B::I16: return TypeKind::I16;
        case B::I32: return TypeKind::I32;
        case B::I64: return TypeKind::I64;
        case B::Isize: return TypeKind::Isize;
        case B::Void: return TypeKind::Void;
        case B::F32: return TypeKind::F32;
        case B::F64: return TypeKind::F64;
        case B::Bool: return TypeKind::Bool;
        case B::Rune: return TypeKind::Rune;
        case B::Char: return TypeKind::Char;
    }
    return TypeKind::Error;
}

class TypeResolver {
public:
    explicit TypeResolver(AnalysisContext& context) : ctx_(context) {}

    // nullptr in, nullptr out (a missing optional type). Otherwise always a type.
    const Type* resolve(const SourceUnit& unit, Scope& scope, const ast::Node* node, TypeUse use = TypeUse::Value) {
        if (!node) return nullptr;
        const TypeRegistry& reg = ctx_.registry;
        switch (node->kind) {
            case ast::Kind::BuiltinType:
                return reg.primitive(type_kind_of(static_cast<const ast::BuiltinType&>(*node).type));
            case ast::Kind::NamedType: return named(unit, scope, static_cast<const ast::NamedType&>(*node), use);
            case ast::Kind::RefType: {
                const auto& r = static_cast<const ast::RefType&>(*node);
                return pointer_like(unit, scope, node->span, r.is_mut, r.inner.get(), /*is_ref=*/true);
            }
            case ast::Kind::PtrType: {
                const auto& p = static_cast<const ast::PtrType&>(*node);
                return pointer_like(unit, scope, node->span, p.is_mut, p.inner.get(), /*is_ref=*/false);
            }
            case ast::Kind::ArrayType: return array(unit, scope, static_cast<const ast::ArrayType&>(*node));
            case ast::Kind::AutoType:
                ctx_.error(unit, node->span, "`auto` is not allowed here");
                return reg.error_type();
            case ast::Kind::ErrorType: return reg.error_type();   // the parser already complained
            default:
                ctx_.error(unit, node->span, "expected a type");
                return reg.error_type();
        }
    }

    // Resolves `[module.]%Name` to a type symbol; reports and returns null on failure.
    TypeSymbol* resolve_type_path(const SourceUnit& unit, Scope& scope, const ast::Path& path) {
        return resolve_type_parts(unit, scope, path_parts(unit, path));
    }

    TypeSymbol* resolve_type_parts(const SourceUnit& unit, Scope& scope, const std::vector<PathPart>& parts) {
        if (parts.empty()) return nullptr;
        const PathPart& last = parts.back();
        if (last.kind != ast::PathSegmentKind::TypeName) {
            ctx_.error(unit, last.span, "expected a type name; user-defined types are written with `%`, as in `%" +
                                            std::string(last.name) + "`");
            return nullptr;
        }
        const ModuleSymbol* from = scope.module();
        if (!from) {
            ctx_.error(unit, last.span, "a type path must be resolved from a file scope");
            return nullptr;
        }
        const Name name = ctx_.symbols.find_name(last.name);

        if (parts.size() == 1) {
            Scope::Found found = name ? scope.lookup(name, Sigil::Type) : Scope::Found{};
            if (!found) {
                ctx_.error(unit, last.span, "unknown type `%" + std::string(last.name) + "`");
                return nullptr;
            }
            return static_cast<TypeSymbol*>(found.entry->symbol);
        }

        const ModuleSymbol* target = resolve_module_path(unit, *from, parts, parts.size() - 1);
        if (!target) return nullptr;
        const ScopeEntry* entry = name ? ctx_.scopes.file(*target).find_local(name, Sigil::Type) : nullptr;
        if (!entry) {
            ctx_.error(unit, last.span, "module `" + target->path + "` has no type `%" + std::string(last.name) + "`");
            return nullptr;
        }
        auto* type = static_cast<TypeSymbol*>(entry->symbol);
        if (!type->visible_from(*from)) {
            ctx_.error(unit, last.span, "type `%" + std::string(last.name) + "` is private to module `" + target->path + "`",
                       {ctx_.note_at(*type, "declared here")});
            return nullptr;
        }
        mark_import_used(*from, *target);
        return type;
    }

    // The module named by the first `count` parts of a path, which must be imported
    // by `from`. Reports and returns null if it is unknown or not imported.
    const ModuleSymbol* resolve_module_path(const SourceUnit& unit, const ModuleSymbol& from,
                                            const std::vector<PathPart>& parts, size_t count) {
        for (size_t i = 0; i < count; ++i) {
            if (parts[i].kind != ast::PathSegmentKind::Identifier) {
                ctx_.error(unit, parts[i].span, "a module path is made of plain identifiers");
                return nullptr;
            }
        }
        const std::string path = join_path(parts, count);
        const source::Span span{parts.front().span.file, parts.front().span.start, parts[count - 1].span.end};
        const ModuleSymbol* module = ctx_.symbols.find_module(path);
        if (!module) {
            ctx_.error(unit, span, "unknown module `" + path + "`");
            return nullptr;
        }
        if (!from.imports_module(*module)) {
            ctx_.error(unit, span, "module `" + path + "` is not imported; add `import " + path + ";`");
            return nullptr;
        }
        return module;
    }

    static void mark_import_used(const ModuleSymbol& from, const ModuleSymbol& target) {
        if (const Import* import = from.find_import(target)) import->used = true;
    }

    // The first non-`pub` user type reachable by value or through a pointer,
    // reference or array in `type`; null if the type can be exposed. A `pub`
    // declaration may not expose a private type.
    const TypeSymbol* private_type_in(const Type* type) const {
        while (type) {
            switch (type->kind) {
                case TypeKind::Struct: {
                    const TypeSymbol* s = ctx_.symbols.type_symbol(type);
                    return (s && !s->is_pub) ? s : nullptr;
                }
                case TypeKind::Ref: type = as_ref(type)->pointee(); break;
                case TypeKind::Ptr: type = as_ptr(type)->pointee(); break;
                case TypeKind::Array: type = as_array(type)->element(); break;
                default: return nullptr;
            }
        }
        return nullptr;
    }

    // Reports a `pub` declaration whose type mentions a private type. True if clean.
    bool check_exposure(const SourceUnit& unit, source::Span span, const Type* type, std::string_view what) {
        const TypeSymbol* hidden = private_type_in(type);
        if (!hidden) return true;
        ctx_.error(unit, span,
                   "a `pub` " + std::string(what) + " cannot expose the private type `%" + std::string(hidden->name.view()) + "`",
                   {ctx_.note_at(*hidden, "declared here without `pub`")});
        return false;
    }

private:
    const Type* named(const SourceUnit& unit, Scope& scope, const ast::NamedType& node, TypeUse use) {
        const TypeRegistry& reg = ctx_.registry;
        if (!node.path) return reg.error_type();
        const std::vector<PathPart> parts = path_parts(unit, *node.path);
        // `void` is the one type spelled as a plain identifier.
        // TODO(OPEN): whether the grammar makes `void` a keyword; the draft allows `-> void`.
        if (parts.size() == 1 && parts[0].kind == ast::PathSegmentKind::Identifier && parts[0].name == "void") {
            if (use == TypeUse::Value) {
                ctx_.error(unit, node.span, "`void` is only allowed as a function result or a pointee");
                return reg.error_type();
            }
            return reg.void_type();
        }
        TypeSymbol* symbol = resolve_type_path(unit, scope, *node.path);
        return symbol ? static_cast<const Type*>(symbol->type) : reg.error_type();
    }

    const Type* pointer_like(const SourceUnit& unit, Scope& scope, source::Span span, bool is_mut, const ast::Node* inner,
                             bool is_ref) {
        const Type* pointee = resolve(unit, scope, inner, TypeUse::Pointee);
        if (!pointee) return ctx_.registry.error_type();
        const TypeProblem problem = is_ref ? TypeRegistry::ref_problem(pointee) : TypeRegistry::ptr_problem(pointee);
        switch (problem) {
            case TypeProblem::None:
                return is_ref ? ctx_.registry.ref(is_mut, pointee) : ctx_.registry.ptr(is_mut, pointee);
            case TypeProblem::ErrorOperand: return ctx_.registry.error_type();
            case TypeProblem::VoidPointee:
                ctx_.error(unit, span, "a reference to `void` is not allowed; use `*void` for an untyped pointer");
                break;
            case TypeProblem::RefToRef:
                ctx_.error(unit, span, "a reference to a reference is not allowed; `&&T` is not a type");
                break;
            default: ctx_.error(unit, span, "invalid pointee type"); break;
        }
        return ctx_.registry.error_type();
    }

    const Type* array(const SourceUnit& unit, Scope& scope, const ast::ArrayType& node) {
        const Type* element = resolve(unit, scope, node.element.get(), TypeUse::Value);
        const std::optional<uint64_t> length = array_length(unit, scope, node.size.get());
        if (!element || !length) return ctx_.registry.error_type();
        switch (TypeRegistry::array_problem(*length, element)) {
            case TypeProblem::None: return ctx_.registry.array(*length, element);
            case TypeProblem::ErrorOperand: return ctx_.registry.error_type();
            case TypeProblem::ZeroLength:
                ctx_.error(unit, node.size ? node.size->span : node.span, "an array needs at least one element");
                break;
            case TypeProblem::VoidElement:
                ctx_.error(unit, node.span, "an array cannot hold `void`");
                break;
            default: ctx_.error(unit, node.span, "invalid array element type"); break;
        }
        return ctx_.registry.error_type();
    }

    std::optional<uint64_t> array_length(const SourceUnit& unit, Scope& scope, const ast::Node* expr) {
        if (!expr) return std::nullopt;
        if (ctx_.array_length_hook) return ctx_.array_length_hook(unit, scope, *expr);
        if (expr->kind == ast::Kind::IntLit) {
            const auto& lit = static_cast<const ast::IntLit&>(*expr);
            if (auto v = parse_int_digits(text_of(unit, lit.digits), lit.base)) return v;
            ctx_.error(unit, expr->span, "array length is too large");
            return std::nullopt;
        }
        if (expr->kind == ast::Kind::ErrorExpr) return std::nullopt;
        // TODO: constant expressions (`[$N]T`, `[2 * $N]T`) once the constant evaluator exists.
        ctx_.error(unit, expr->span, "only an integer literal is accepted as an array length for now");
        return std::nullopt;
    }

    AnalysisContext& ctx_;
};

} // namespace xenon::semantic