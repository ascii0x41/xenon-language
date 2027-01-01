#pragma once

// semantic/analyser/passes/declarations.h
//
// Symbol collection. Names are declared first and meanings resolved after, so
// declaration order never matters (types may refer to types written later, a
// constant may be used before it is written).
//
//   3  declare_items         each module-level item gets its symbol: types (with an
//                            incomplete struct), constants. Impls and functions
//                            are queued, since their signatures need types.
//   4  resolve_struct_fields resolve field types, apply `$[layout("C")]`, complete
//                            every struct and report what the registry repaired
//   5  resolve_constants     resolve declared constant types
//   6  collect_impls         `impl %T { ... }`: methods, static functions, constants
//                            and statics become members of the type symbol
//   7  declare_functions     module-level `func` and `extern func` join their
//                            scope's overload sets
//
// ASSUMPTIONS about the parser's AST, each isolated so it is cheap to change:
//   * Inside an `impl`, a MethodDecl is a method (needs a receiver) and a FuncDecl
//     is a `static func` (must have none).
//   * `mut self` is not representable: SelfParam has only a form.
//
// Not done here (later passes): constant values, function bodies, FFI checks on
// `extern` signatures and `$[layout("C")]` fields, required functions.

#include <cctype>
#include <string>
#include <vector>

#include "semantic/analyser/attributes.h"
#include "semantic/analyser/context.h"
#include "semantic/analyser/type_resolver.h"

namespace xenon::semantic {

namespace detail {

// `const` and `static` carry `pub` on the VarDecl; without it they are private to
// their module (impl members: to the impl's module).
inline bool variable_is_public(const ast::VarDecl& decl) { return decl.is_public; }

inline std::string describe_type(const Type* t) { return to_string(t, /*qualify_structs=*/true); }

// One diagnostic for a rejected declaration, worded by the rule it broke.
inline void report_declare_failure(AnalysisContext& ctx, const SourceUnit& unit, source::Span span, const std::string& what,
                                   const DeclareResult& result, const TypeSymbol* owner = nullptr) {
    std::vector<diagnostics::Diagnostic> notes;
    if (result.existing) notes.push_back(ctx.note_at(*result.existing, "previously declared here"));
    const std::string in_type = owner ? " in `%" + std::string(owner->name.view()) + "`" : "";
    switch (result.status) {
        case DeclareStatus::Ok: return;
        case DeclareStatus::Redeclared:
            ctx.error(unit, span, what + " is already declared" + (owner ? in_type : " in this scope"), notes);
            break;
        case DeclareStatus::DuplicateSignature:
            ctx.error(unit, span, what + " has the same signature as an existing overload", notes);
            break;
        case DeclareStatus::ExternOverload:
            ctx.error(unit, span, "an `extern` function cannot be overloaded: " + what, notes);
            break;
        case DeclareStatus::ExternMember:
            ctx.error(unit, span, "an `extern` function cannot be a member of an `impl`: " + what, notes);
            break;
        case DeclareStatus::MixedReceivers:
            ctx.error(unit, span, what + " mixes by-value and reference receivers under one method name", notes);
            break;
        case DeclareStatus::ExtensionClash:
            ctx.error(unit, span,
                      what + " already exists in an `impl` from another module; overload sets never span modules", notes);
            break;
        case DeclareStatus::FieldClash:
            ctx.error(unit, span, what + " has the same name as a field" + in_type, notes);
            break;
    }
}

} // namespace detail

// ---------------------------------------------------------------------------
// 3. declare_items
// ---------------------------------------------------------------------------

namespace detail {

inline void declare_type(AnalysisContext& ctx, const SourceUnit& unit, ModuleSymbol& module, const ast::TypeDecl& decl) {
    const std::string_view name = type_name_text(unit, decl.name);
    if (name.empty()) return;   // parser error
    StructType* struct_type = ctx.registry.create_struct(std::string(name), module.path);
    TypeSymbol& symbol = ctx.symbols.add_type(name, decl.is_public, module, struct_type, decl.name);
    ctx.record(symbol, &decl, unit);
    const DeclareResult declared = ctx.scopes.declare_item(symbol);
    if (!declared.ok()) report_declare_failure(ctx, unit, decl.name, "type `%" + std::string(name) + "`", declared);
    // Even a rejected duplicate is completed later, so no struct is left incomplete.
    ctx.type_work.push_back({&symbol, &decl, &unit});
}

// Both ordinary and compile-time constant names use an upper-case first letter.
inline bool valid_constant_name(AnalysisContext& ctx, const SourceUnit& unit, const ast::VarDecl& decl, std::string_view name) {
    if (!decl.name || (decl.name->name_kind != ast::DeclNameKind::CompileTimeName &&
                       decl.name->name_kind != ast::DeclNameKind::Identifier)) {
        ctx.error(unit, decl.name ? decl.name->span : decl.span, "a constant's name must be `NAME` or `$NAME`");
        return false;
    }
    if (name.empty() || !std::isupper(static_cast<unsigned char>(name.front()))) {
        ctx.error(unit, decl.name->span, "a constant's name must start with an upper-case letter");
        return false;
    }
    return true;
}

inline void declare_module_variable(AnalysisContext& ctx, const SourceUnit& unit, ModuleSymbol& module,
                                    const ast::VarDecl& decl) {
    switch (decl.storage) {
        case ast::StorageKind::Let:
            ctx.error(unit, decl.span, "`let` is only allowed inside a function");
            return;
        case ast::StorageKind::Static:
            ctx.error(unit, decl.span, "`static` is only allowed inside an `impl` block");
            return;
        case ast::StorageKind::Const: break;
    }
    const std::string_view name = decl_name_text(unit, decl.name.get());
    if (!valid_constant_name(ctx, unit, decl, name)) return;
    if (decl.is_mut) {
        ctx.error(unit, decl.span, "`const mut` is not allowed; a constant is a value, not a place");
    }
    const bool compile_time = decl.name->name_kind == ast::DeclNameKind::CompileTimeName;
    ConstantSymbol& symbol = ctx.symbols.add_constant(name, variable_is_public(decl), module, decl.name->span, compile_time);
    ctx.record(symbol, &decl, unit);
    const DeclareResult declared = ctx.scopes.declare_item(symbol);
    const std::string written = (compile_time ? "$" : "") + std::string(name);
    if (!declared.ok()) report_declare_failure(ctx, unit, decl.name->span, "constant `" + written + "`", declared);
    ctx.const_work.push_back({&symbol, &decl, &unit});
}

} // namespace detail

inline void declare_items(AnalysisContext& ctx) {
    for (const SourceUnit& unit : ctx.input.units) {
        ModuleSymbol* module = ctx.module_of(unit);
        if (!module) continue;
        for_each_item(ctx, unit, [&](const ast::Node& item) {
            switch (item.kind) {
                case ast::Kind::TypeDecl: detail::declare_type(ctx, unit, *module, static_cast<const ast::TypeDecl&>(item)); break;
                case ast::Kind::VarDecl:
                    detail::declare_module_variable(ctx, unit, *module, static_cast<const ast::VarDecl&>(item));
                    break;
                case ast::Kind::ImplDecl: ctx.impl_work.push_back({static_cast<const ast::ImplDecl*>(&item), &unit}); break;
                case ast::Kind::FuncDecl:
                case ast::Kind::ExternDecl: ctx.function_work.push_back({&item, &unit}); break;
                default: ctx.error(unit, item.span, "this cannot appear at module level"); break;
            }
        });
    }
}

// ---------------------------------------------------------------------------
// 4. resolve_struct_fields
// ---------------------------------------------------------------------------

inline void resolve_struct_fields(AnalysisContext& ctx) {
    TypeResolver resolver(ctx);
    for (const TypeWork& work : ctx.type_work) {
        const SourceUnit& unit = *work.unit;
        Scope& scope = ctx.file_scope(*work.symbol->module());
        const ParsedAttributes attributes = parse_attributes(ctx, unit, work.decl->attributes, AttributeTarget::Type);

        std::vector<StructField> fields;
        for (const ast::NodePtr& member : work.decl->members) {
            if (!member) continue;
            switch (member->kind) {
                case ast::Kind::ErrorItem: break;
                case ast::Kind::FieldDecl: {
                    const auto& field = static_cast<const ast::FieldDecl&>(*member);
                    const std::string_view name = text_of(unit, field.name);
                    parse_attributes(ctx, unit, field.attributes, AttributeTarget::Other);
                    const Type* type = resolver.resolve(unit, scope, field.type.get(), TypeUse::Value);
                    if (!type) type = ctx.registry.error_type();
                    if (field.is_public) {
                        resolver.check_exposure(unit, field.type ? field.type->span : field.span, type, "field");
                    }
                    fields.push_back({std::string(name), type, field.is_public, field.name});
                    break;
                }
                default: ctx.error(unit, member->span, "only fields can appear in a `type` declaration"); break;
            }
        }

        const std::string type_name = "%" + std::string(work.symbol->name.view());
        const std::vector<StructIssue> issues = ctx.registry.complete_struct(
            work.symbol->type, fields, attributes.layout_c ? LayoutAttribute::C : LayoutAttribute::Default);
        for (const StructIssue& issue : issues) {
            const StructField* field = issue.field_index < fields.size() ? &fields[issue.field_index] : nullptr;
            const source::Span at = field ? field->span : work.decl->name;
            switch (issue.problem) {
                case StructProblem::DuplicateField:
                    ctx.error(unit, at, "duplicate field `" + field->name + "` in `" + type_name + "`");
                    break;
                case StructProblem::InvalidFieldType:
                    ctx.error(unit, at, "field `" + field->name + "` cannot have this type");
                    break;
                case StructProblem::SelfContaining:
                    ctx.error(unit, at,
                              "`" + type_name + "` contains itself by value through field `" + field->name +
                                  "`; recurse through a pointer such as `*" + type_name + "`");
                    break;
                case StructProblem::EmptyCLayout:
                    ctx.error(unit, work.decl->name, "`" + type_name + "` has `$[layout(\"C\")]` but no fields; C has no empty structs");
                    break;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 5. resolve_constants
// ---------------------------------------------------------------------------

namespace detail {

// Resolves the declared type of a constant or static (module level or in an impl).
inline const Type* resolve_variable_type(AnalysisContext& ctx, TypeResolver& resolver, const SourceUnit& unit, Scope& scope,
                                         const ast::VarDecl& decl, bool is_pub, const char* what) {
    const TypeRegistry& reg = ctx.registry;
    if (!decl.type || decl.type->kind == ast::Kind::AutoType) {
        ctx.error(unit, decl.name ? decl.name->span : decl.span, std::string("the type of a ") + what + " must be written explicitly");
        return reg.error_type();
    }
    const Type* type = resolver.resolve(unit, scope, decl.type.get(), TypeUse::Value);
    if (type->kind == TypeKind::Ref) {
        ctx.error(unit, decl.type->span, std::string("a ") + what + " cannot have a reference type");
        type = reg.error_type();
    }
    if (!decl.initializer) {
        ctx.error(unit, decl.name ? decl.name->span : decl.span, std::string("a ") + what + " needs an initializer");
    }
    if (is_pub) resolver.check_exposure(unit, decl.type->span, type, what);
    return type;
}

} // namespace detail

inline void resolve_constants(AnalysisContext& ctx) {
    TypeResolver resolver(ctx);
    for (const ConstWork& work : ctx.const_work) {
        Scope& scope = ctx.file_scope(*work.symbol->module());
        work.symbol->type = detail::resolve_variable_type(ctx, resolver, *work.unit, scope, *work.decl, work.symbol->is_pub, "constant");
    }
}

// ---------------------------------------------------------------------------
// Functions (shared by impls and module level)
// ---------------------------------------------------------------------------

namespace detail {

struct FunctionSpec {
    const ast::Node* decl = nullptr;
    bool is_public = false;
    source::Span name{};
    const ast::Node* self_param = nullptr;
    const std::vector<ast::NodePtr>* parameters = nullptr;
    const ast::Node* return_type = nullptr;
    const ast::AttributeLists* attributes = nullptr;
    AttributeTarget target = AttributeTarget::Function;
    TypeSymbol* owner = nullptr;   // the type of an impl member
    bool is_static = false;
    bool is_extern = false;
};

// Makes the FunctionSymbol with its signature resolved. Always returns a symbol,
// even with errors (their types are Error), so a bad parameter does not make every
// call to the function report "unknown function" as well. The caller declares it.
inline FunctionSymbol& build_function(AnalysisContext& ctx, TypeResolver& resolver, const SourceUnit& unit, Scope& scope,
                                      const FunctionSpec& spec) {
    const ModuleSymbol& module = *scope.module();
    const TypeRegistry& reg = ctx.registry;
    FunctionSymbol& f = ctx.symbols.add_function(text_of(unit, spec.name), spec.is_public, module, spec.name);
    ctx.record(f, spec.decl, unit);
    f.is_extern = spec.is_extern;
    f.is_static = spec.is_static;
    f.owner_type = spec.owner;
    f.signature.owner = spec.owner ? static_cast<const Type*>(spec.owner->type) : nullptr;

    if (spec.attributes) {
        const ParsedAttributes attributes = parse_attributes(ctx, unit, *spec.attributes, spec.target);
        f.attributes.noreturn = attributes.noreturn;
        f.attributes.link_name = attributes.link_name;
    }

    if (spec.self_param && spec.self_param->kind == ast::Kind::SelfParam) {
        const auto& self = static_cast<const ast::SelfParam&>(*spec.self_param);
        switch (self.form) {
            case ast::SelfParamKind::Value: f.signature.receiver = ReceiverForm::Value; break;
            case ast::SelfParamKind::Ref: f.signature.receiver = ReceiverForm::Ref; break;
            case ast::SelfParamKind::RefMut: f.signature.receiver = ReceiverForm::RefMut; break;
        }
    }

    if (spec.parameters) {
        for (const ast::NodePtr& node : *spec.parameters) {
            if (!node || node->kind != ast::Kind::Param) continue;
            const auto& param = static_cast<const ast::Param&>(*node);
            const Type* type = resolver.resolve(unit, scope, param.type.get(), TypeUse::Value);
            if (!type) type = reg.error_type();
            if (spec.is_public) {
                resolver.check_exposure(unit, param.type ? param.type->span : param.span, type, "function");
            }
            const std::string_view name = decl_name_text(unit, param.name.get());
            f.signature.parameters.push_back(type);
            f.parameters.push_back({name.empty() ? Name() : ctx.symbols.intern(name), type, false, param.span});
        }
    }

    const Type* result = spec.return_type ? resolver.resolve(unit, scope, spec.return_type, TypeUse::Return) : reg.void_type();
    if (!result) result = reg.error_type();
    f.return_type = result;
    if (spec.is_public && spec.return_type) resolver.check_exposure(unit, spec.return_type->span, result, "function");
    if (f.attributes.noreturn && result != reg.void_type() && result != reg.error_type()) {
        ctx.error(unit, spec.return_type ? spec.return_type->span : spec.name,
                  "a `$[noreturn]` function must omit its return type or return `void`");
    }

    if (spec.is_extern) {
        const std::string symbol = f.link_symbol();
        auto [it, inserted] = ctx.extern_symbols.emplace(symbol, &f);
        // Same name in the same module is reported as an overload when it is declared;
        // saying "same symbol" as well would be a second error for one mistake.
        const bool reported_as_overload = !inserted && it->second->name == f.name && it->second->module() == f.module();
        if (!inserted && !reported_as_overload) {
            ctx.error(unit, spec.name, "two `extern` declarations bind the symbol `" + symbol + "`",
                      {ctx.note_at(*it->second, "first bound here")});
        }
    }

    ctx.functions.push_back(&f);
    return f;
}

} // namespace detail

// ---------------------------------------------------------------------------
// 6. collect_impls
// ---------------------------------------------------------------------------

namespace detail {

inline void collect_impl_function(AnalysisContext& ctx, TypeResolver& resolver, const SourceUnit& unit, Scope& scope,
                                  TypeSymbol& owner, const ast::Node& member) {
    FunctionSpec spec;
    spec.decl = &member;
    spec.owner = &owner;
    const ast::MethodDecl* method = nullptr;
    const ast::FuncDecl* function = nullptr;
    if (member.kind == ast::Kind::MethodDecl) {
        method = static_cast<const ast::MethodDecl*>(&member);
        spec.is_public = method->is_public;
        spec.name = method->name;
        spec.self_param = method->self_param.get();
        spec.parameters = &method->parameters;
        spec.return_type = method->return_type.get();
        spec.attributes = &method->attributes;
        spec.target = AttributeTarget::Method;
        if (!spec.self_param) {
            ctx.error(unit, method->name, "a function in an `impl` needs a receiver (`self`, `&self`, `&mut self`) or must be `static`");
        }
    } else {
        function = static_cast<const ast::FuncDecl*>(&member);
        spec.is_public = function->is_public;
        spec.name = function->name;
        spec.self_param = function->self_param.get();
        spec.parameters = &function->parameters;
        spec.return_type = function->return_type.get();
        spec.attributes = &function->attributes;
        spec.target = AttributeTarget::Function;
        spec.is_static = true;
        if (spec.self_param) {
            ctx.error(unit, function->name, "a `static` function cannot have a receiver");
            spec.self_param = nullptr;
        }
    }
    FunctionSymbol& f = build_function(ctx, resolver, unit, scope, spec);
    const DeclareResult declared = owner.declare_function(f);
    if (!declared.ok()) {
        report_declare_failure(ctx, unit, spec.name, "function `" + std::string(f.name.view()) + "`", declared, &owner);
    }
}

inline void collect_impl_variable(AnalysisContext& ctx, TypeResolver& resolver, const SourceUnit& unit, Scope& scope,
                                  TypeSymbol& owner, const ast::VarDecl& decl) {
    const ModuleSymbol& module = *scope.module();
    const bool is_pub = variable_is_public(decl);
    if (decl.storage == ast::StorageKind::Let) {
        ctx.error(unit, decl.span, "`let` is only allowed inside a function");
        return;
    }
    const std::string_view name = decl_name_text(unit, decl.name.get());
    if (name.empty()) return;

    if (decl.storage == ast::StorageKind::Const) {
        if (!valid_constant_name(ctx, unit, decl, name)) return;
        if (decl.is_mut) ctx.error(unit, decl.span, "`const mut` is not allowed; a constant is a value, not a place");
        const bool compile_time = decl.name->name_kind == ast::DeclNameKind::CompileTimeName;
        ConstantSymbol& c = ctx.symbols.add_constant(name, is_pub, module, decl.name->span, compile_time);
        c.owner_type = &owner;
        ctx.record(c, &decl, unit);
        c.type = resolve_variable_type(ctx, resolver, unit, scope, decl, is_pub, "constant");
        const DeclareResult declared = owner.declare_constant(c);
        if (!declared.ok()) report_declare_failure(ctx, unit, decl.name->span, "constant `$" + std::string(name) + "`", declared, &owner);
    } else {
        StaticSymbol& s = ctx.symbols.add_static(name, is_pub, module, decl.name ? decl.name->span : decl.span);
        s.owner_type = &owner;
        s.is_mut = decl.is_mut;
        ctx.record(s, &decl, unit);
        s.type = resolve_variable_type(ctx, resolver, unit, scope, decl, is_pub, "static");
        const DeclareResult declared = owner.declare_static(s);
        if (!declared.ok()) report_declare_failure(ctx, unit, s.span, "static `" + std::string(name) + "`", declared, &owner);
    }
}

} // namespace detail

inline void collect_impls(AnalysisContext& ctx) {
    TypeResolver resolver(ctx);
    for (const ImplWork& work : ctx.impl_work) {
        const SourceUnit& unit = *work.unit;
        ModuleSymbol* module = ctx.module_of(unit);
        if (!module) continue;
        Scope& scope = ctx.file_scope(*module);
        const ast::ImplDecl& decl = *work.decl;

        parse_attributes(ctx, unit, decl.attributes, AttributeTarget::Other);
        if (!decl.type_path) continue;
        TypeSymbol* owner = resolver.resolve_type_path(unit, scope, *decl.type_path);
        if (!owner) continue;   // reported; the members cannot be attached anywhere

        for (const ast::NodePtr& member : decl.members) {
            if (!member) continue;
            switch (member->kind) {
                case ast::Kind::ErrorItem: break;
                case ast::Kind::MethodDecl:
                case ast::Kind::FuncDecl: detail::collect_impl_function(ctx, resolver, unit, scope, *owner, *member); break;
                case ast::Kind::VarDecl:
                    detail::collect_impl_variable(ctx, resolver, unit, scope, *owner, static_cast<const ast::VarDecl&>(*member));
                    break;
                case ast::Kind::ExternDecl:
                    ctx.error(unit, member->span, "an `extern` function cannot be a member of an `impl`");
                    break;
                default: ctx.error(unit, member->span, "this cannot appear in an `impl` block"); break;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 7. declare_functions
// ---------------------------------------------------------------------------

inline void declare_functions(AnalysisContext& ctx) {
    TypeResolver resolver(ctx);
    for (const FunctionWork& work : ctx.function_work) {
        const SourceUnit& unit = *work.unit;
        ModuleSymbol* module = ctx.module_of(unit);
        if (!module) continue;
        Scope& scope = ctx.file_scope(*module);

        detail::FunctionSpec spec;
        spec.decl = work.decl;
        if (work.decl->kind == ast::Kind::ExternDecl) {
            const auto& e = static_cast<const ast::ExternDecl&>(*work.decl);
            spec.is_public = e.is_public;
            spec.name = e.name;
            spec.parameters = &e.parameters;
            spec.return_type = e.return_type.get();
            spec.attributes = &e.attributes;
            spec.target = AttributeTarget::ExternFunction;
            spec.is_extern = true;
        } else {
            const auto& fn = static_cast<const ast::FuncDecl&>(*work.decl);
            spec.is_public = fn.is_public;
            spec.name = fn.name;
            spec.parameters = &fn.parameters;
            spec.return_type = fn.return_type.get();
            spec.attributes = &fn.attributes;
            spec.target = AttributeTarget::Function;
            if (fn.self_param) {
                ctx.error(unit, fn.name, "a function outside an `impl` has no receiver");
            }
        }
        FunctionSymbol& f = detail::build_function(ctx, resolver, unit, scope, spec);
        const DeclareResult declared = ctx.scopes.declare_item(f);
        if (!declared.ok()) {
            detail::report_declare_failure(ctx, unit, spec.name, "function `" + std::string(f.name.view()) + "`", declared);
        }
    }
}

} // namespace xenon::semantic
