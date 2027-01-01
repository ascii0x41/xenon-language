#pragma once

// semantic/analyser/context.h
//
// Everything the passes share. One AnalysisContext lives for one analysis; the
// result hands it back so tests, later passes and codegen can inspect the symbol
// tables.
//
// The side tables here are what the symbols layer deliberately does not hold:
// symbols never point at AST nodes, so the analyser remembers which declaration
// made each symbol. Work lists are filled by the declaration pass so later passes
// do not rescan the tree.

#include <cassert>
#include <charconv>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "astlib/astlib.h"
#include "common/diagnostics/diagnostic_collector.h"
#include "common/source/source_file.h"
#include "semantic/symbols/scope.h"
#include "semantic/symbols/symbols.h"
#include "semantic/types/layout.h"
#include "semantic/types/type_registry.h"
#include "semantic/typed_ast/typed_ast.h"

namespace xenon::semantic {

struct SourceUnit {
    const source::SourceFile* source = nullptr;
    const ast::SourceFile* ast = nullptr;
};

inline std::string_view text_of(const SourceUnit& unit, source::Span span) {
    return unit.source ? unit.source->slice(span) : std::string_view{};
}

inline std::string_view strip_sigil(std::string_view text, char sigil) {
    if (!text.empty() && text.front() == sigil) text.remove_prefix(1);
    return text;
}

inline std::string_view type_name_text(const SourceUnit& unit, source::Span span) {
    return strip_sigil(text_of(unit, span), '%');
}

inline std::string_view const_name_text(const SourceUnit& unit, source::Span span) {
    return strip_sigil(text_of(unit, span), '$');
}

inline std::string_view decl_name_text(const SourceUnit& unit, const ast::DeclName* name) {
    if (!name || name->name_kind == ast::DeclNameKind::Wildcard) return {};
    const std::string_view text = text_of(unit, name->span);
    return name->name_kind == ast::DeclNameKind::CompileTimeName ? strip_sigil(text, '$') : text;
}

struct PathPart {
    std::string_view name;
    ast::PathSegmentKind kind;
    source::Span span;
};

inline std::vector<PathPart> path_parts(const SourceUnit& unit, const ast::Path& path) {
    std::vector<PathPart> parts;
    parts.reserve(path.segments.size());
    for (const ast::PathSegment& segment : path.segments) {
        std::string_view text = text_of(unit, segment.span);
        if (segment.kind == ast::PathSegmentKind::TypeName) text = strip_sigil(text, '%');
        if (segment.kind == ast::PathSegmentKind::CompileTimeName) text = strip_sigil(text, '$');
        parts.push_back({text, segment.kind, segment.span});
    }
    return parts;
}

inline std::string join_path(const std::vector<PathPart>& parts, size_t count) {
    std::string result;
    for (size_t i = 0; i < count && i < parts.size(); ++i) {
        if (i) result += '.';
        result += parts[i].name;
    }
    return result;
}

inline std::string string_literal_value(std::string_view text) {
    if (text.size() >= 2 && text.front() == '"' && text.back() == '"') {
        text = text.substr(1, text.size() - 2);
    }
    return std::string(text);
}

inline std::optional<uint64_t> parse_int_digits(std::string_view digits, ast::NumericBase base) {
    std::string clean;
    for (char c : digits) {
        if (c != '_') clean += c;
    }
    int radix = 10;
    switch (base) {
        case ast::NumericBase::Decimal: radix = 10; break;
        case ast::NumericBase::Hexadecimal: radix = 16; break;
        case ast::NumericBase::Binary: radix = 2; break;
        case ast::NumericBase::Octal: radix = 8; break;
    }
    std::string_view value = clean;
    if (value.size() > 2 && value[0] == '0' &&
        (value[1] == 'x' || value[1] == 'X' || value[1] == 'b' || value[1] == 'B' ||
         value[1] == 'o' || value[1] == 'O')) {
        value.remove_prefix(2);
    }
    if (value.empty()) return std::nullopt;
    uint64_t result = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result, radix);
    if (error != std::errc() || end != value.data() + value.size()) return std::nullopt;
    return result;
}

struct AnalyserInput {
    // Every parsed file: the listed project files and the environment's runtime.
    std::vector<SourceUnit> units;
    // What the program is compiled for: pointer width, alignment cap, null address.
    TargetInfo target;
    // TODO: environment required_functions.
};

// Which declaration made a symbol.
struct DeclRef {
    const ast::Node* node = nullptr;
    const SourceUnit* unit = nullptr;
};

// ---- work lists ------------------------------------------------------------

struct TypeWork {
    TypeSymbol* symbol;
    const ast::TypeDecl* decl;
    const SourceUnit* unit;
};
struct ConstWork {
    ConstantSymbol* symbol;
    const ast::VarDecl* decl;
    const SourceUnit* unit;
};
struct ImplWork {
    const ast::ImplDecl* decl;
    const SourceUnit* unit;
};
// A module-level `func` or `extern func`.
struct FunctionWork {
    const ast::Node* decl;
    const SourceUnit* unit;
};

class AnalysisContext {
public:
    AnalysisContext(const AnalyserInput& in, diagnostics::DiagnosticCollector& diagnostics)
        : input(in), sink(diagnostics), layout(in.target), unit_modules_(in.units.size(), nullptr) {}
    AnalysisContext(const AnalysisContext&) = delete;
    AnalysisContext& operator=(const AnalysisContext&) = delete;

    const AnalyserInput input;
    diagnostics::DiagnosticCollector& sink;

    TypeRegistry registry;
    LayoutEngine layout;
    SymbolTable symbols;
    ScopeTree scopes;

    // symbol -> declaration (the side table the symbols layer leaves to us)
    std::unordered_map<const Symbol*, DeclRef> declarations;

    // work lists, in source order
    std::vector<TypeWork> type_work;
    std::vector<ConstWork> const_work;
    std::vector<ImplWork> impl_work;
    std::vector<FunctionWork> function_work;

    // Every function symbol with its resolved signature, free and member, in
    // declaration order. Bodies are checked from this list in a later pass.
    std::vector<FunctionSymbol*> functions;

    // The typed program being built. Every function symbol gets its Function shell
    // before any body is checked, so a call can point at a body not yet built.
    tast::Program program;
    std::unordered_map<const FunctionSymbol*, tast::Function*> tast_functions;
    std::unordered_map<const StaticSymbol*, const tast::Global*> tast_globals;

    // linker symbol -> the extern function that claimed it
    std::unordered_map<std::string, const FunctionSymbol*> extern_symbols;

    // Array lengths are constant expressions. The constant evaluator will install
    // itself here; until then only integer literals are accepted (see
    // TypeResolver). Returns the length, or nullopt after reporting an error.
    std::function<std::optional<uint64_t>(const SourceUnit&, Scope&, const ast::Node&)> array_length_hook;
    // Owns the ConstEvaluator (const_eval.h) that the hook above calls.
    std::shared_ptr<void> const_evaluator;

    // True once every path in the program has been resolved, so an import that is
    // still unmarked really is unused. Type paths and constant paths mark imports
    // as they resolve; function bodies are the last users, so the body checker
    // sets this when it finishes. Until then report_unused_imports stays silent
    // rather than warn about imports that are only used inside bodies.
    bool import_use_complete = false;

    // ---- units and modules ------------------------------------------------

    size_t unit_index(const SourceUnit& unit) const {
        const size_t i = static_cast<size_t>(&unit - input.units.data());
        assert(i < input.units.size());
        return i;
    }
    // Null when the unit's module could not be registered (duplicate name, ...).
    ModuleSymbol* module_of(const SourceUnit& unit) const { return unit_modules_[unit_index(unit)]; }
    void set_module(const SourceUnit& unit, ModuleSymbol* module) { unit_modules_[unit_index(unit)] = module; }
    const SourceUnit* unit_of(const ModuleSymbol& module) const {
        for (size_t i = 0; i < unit_modules_.size(); ++i) {
            if (unit_modules_[i] == &module) return &input.units[i];
        }
        return nullptr;
    }
    Scope& file_scope(const ModuleSymbol& module) { return scopes.file(module); }

    // ---- declarations -----------------------------------------------------

    void record(const Symbol& symbol, const ast::Node* node, const SourceUnit& unit) {
        declarations[&symbol] = {node, &unit};
    }
    const DeclRef* declaration_of(const Symbol& symbol) const {
        auto it = declarations.find(&symbol);
        return it == declarations.end() ? nullptr : &it->second;
    }

    // ---- diagnostics ------------------------------------------------------

    size_t error_count() const { return errors_; }
    bool has_errors() const { return errors_ > 0; }

    void error(const SourceUnit&, source::Span span, std::string message,
               std::vector<diagnostics::Diagnostic> notes = {}) {
        ++errors_;
        sink.error(std::move(message), span);
        for (diagnostics::Diagnostic& note : notes) sink.report(std::move(note));
    }
    void warning(const SourceUnit&, source::Span span, std::string message,
                 std::vector<diagnostics::Diagnostic> notes = {}) {
        sink.warning(std::move(message), span);
        for (diagnostics::Diagnostic& note : notes) sink.report(std::move(note));
    }

    // "previously declared here" for an earlier symbol.
    diagnostics::Diagnostic note_at(const Symbol& symbol, std::string message) const {
        return {diagnostics::Severity::note, std::move(message), symbol.span};
    }

private:
    size_t errors_ = 0;
    std::vector<ModuleSymbol*> unit_modules_;
};

// ---- shared helpers --------------------------------------------------------

// Calls `fn(node)` for each top-level item of a unit, skipping parser error nodes.
template <class F>
void for_each_item(AnalysisContext& ctx, const SourceUnit& unit, F&& fn) {
    (void)ctx;
    for (const ast::ItemPtr& item : unit.ast->items) {
        if (item && item->kind != ast::Kind::ErrorItem) fn(*item);
    }
}

} // namespace xenon::semantic
