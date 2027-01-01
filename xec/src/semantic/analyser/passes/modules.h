#pragma once

// semantic/analyser/passes/modules.h
//
// Pass 1, declare_modules: one ModuleSymbol per file.
//   * a file with `module a.b;` is the named module `a.b`; a file without one is
//     a global-scope file (no path, any number allowed)
//   * errors: the same file listed twice, two files declaring one module, a module
//     name that is not plain identifiers, and a name under the reserved root `std`
//     (a user module may not be called `std` or start with `std.`)
//
// Pass 2, resolve_imports: fill each module's import list.
//   * `import a.b;` names a whole module; there are no aliases, globs or item imports
//   * errors: a module no file declares (with a hint when only a longer path
//     exists, since a prefix alone is not a module), a module importing itself, and
//     import cycles
//   * a repeated import is a warning; the draft does not say, so it is not an error
//     TODO(OPEN): repeated import
//   * imports are not transitive and never re-exported, which needs no code: each
//     ModuleSymbol keeps only what its own file imported
//
// Both passes tolerate each other's failures: a file whose module could not be
// registered is skipped by every later pass.

#include <string>
#include <unordered_map>
#include <vector>

#include "semantic/analyser/context.h"

namespace xenon::semantic {

inline void declare_modules(AnalysisContext& ctx) {
    std::unordered_map<std::string, size_t> listed;
    for (const SourceUnit& unit : ctx.input.units) {
        if (!unit.source || !unit.ast) continue;
        const std::string& file = unit.source->path();
        if (!listed.emplace(file, ctx.unit_index(unit)).second) {
            ctx.error(unit, unit.ast->span, "file `" + file + "` is listed twice");
            continue;
        }

        const ast::Node* declaration = unit.ast->module.get();
        if (!declaration) {
            ModuleSymbol& global_file = ctx.symbols.add_global_scope_file(file, unit.ast->span);
            ctx.set_module(unit, &global_file);
            ctx.record(global_file, unit.ast, unit);
            continue;
        }
        if (declaration->kind != ast::Kind::ModuleDecl) continue;   // parser error node
        const auto& module_decl = static_cast<const ast::ModuleDecl&>(*declaration);
        if (!module_decl.path) continue;

        const std::vector<PathPart> parts = path_parts(unit, *module_decl.path);
        bool plain = !parts.empty();
        for (const PathPart& part : parts) plain = plain && part.kind == ast::PathSegmentKind::Identifier;
        if (!plain) {
            ctx.error(unit, module_decl.path->span, "a module name is made of plain identifiers joined by `.`");
            continue;
        }
        const std::string path = join_path(parts, parts.size());
        if (path == "std" || path.rfind("std.", 0) == 0) {
            ctx.error(unit, module_decl.path->span, "the module root `std` is reserved for the standard library");
            continue;
        }

        ModuleSymbol* module = ctx.symbols.add_module(path, file, declaration->span);
        if (!module) {
            const ModuleSymbol* first = ctx.symbols.find_module(path);
            ctx.error(unit, module_decl.path->span, "module `" + path + "` is declared by more than one file",
                      {ctx.note_at(*first, "first declared here")});
            continue;
        }
        ctx.set_module(unit, module);
        ctx.record(*module, declaration, unit);
    }
}

namespace detail {

// Depth-first search for import cycles. White = unvisited, grey = on the current
// path, black = finished. Each back edge is one cycle, reported once at the import
// that closes it.
class ImportCycleFinder {
public:
    explicit ImportCycleFinder(AnalysisContext& c) : ctx_(c) {}

    void run() {
        for (ModuleSymbol* module : ctx_.symbols.modules()) {
            if (colour_[module] == Colour::White) visit(*module);
        }
    }

private:
    enum class Colour : uint8_t { White, Grey, Black };

    void visit(const ModuleSymbol& module) {
        colour_[&module] = Colour::Grey;
        path_.push_back(&module);
        for (const Import& import : module.imports) {
            const ModuleSymbol* next = import.module;
            if (colour_[next] == Colour::Grey) {
                report(module, import, *next);
            } else if (colour_[next] == Colour::White) {
                visit(*next);
            }
        }
        path_.pop_back();
        colour_[&module] = Colour::Black;
    }

    void report(const ModuleSymbol& from, const Import& closing, const ModuleSymbol& start) {
        std::string chain;
        bool inside = false;
        for (const ModuleSymbol* m : path_) {
            if (m == &start) inside = true;
            if (inside) chain += m->path + " -> ";
        }
        chain += start.path;
        if (const SourceUnit* unit = ctx_.unit_of(from)) {
            ctx_.error(*unit, closing.span, "import cycle: " + chain);
        }
    }

    AnalysisContext& ctx_;
    std::unordered_map<const ModuleSymbol*, Colour> colour_;
    std::vector<const ModuleSymbol*> path_;
};

} // namespace detail

inline void resolve_imports(AnalysisContext& ctx) {
    for (const SourceUnit& unit : ctx.input.units) {
        ModuleSymbol* module = ctx.module_of(unit);
        if (!module) continue;
        for (const ast::NodePtr& node : unit.ast->imports) {
            if (!node || node->kind != ast::Kind::ImportDecl) continue;
            const auto& import = static_cast<const ast::ImportDecl&>(*node);
            if (!import.path) continue;

            const std::vector<PathPart> parts = path_parts(unit, *import.path);
            bool plain = !parts.empty();
            for (const PathPart& part : parts) plain = plain && part.kind == ast::PathSegmentKind::Identifier;
            if (!plain) {
                ctx.error(unit, import.path->span, "an import names a module with plain identifiers joined by `.`");
                continue;
            }
            const std::string path = join_path(parts, parts.size());
            const ModuleSymbol* target = ctx.symbols.find_module(path);
            if (!target) {
                std::string message = "no file declares module `" + path + "`";
                for (const ModuleSymbol* m : ctx.symbols.modules()) {
                    if (!m->path.empty() && m->path.rfind(path + ".", 0) == 0) {
                        message += " (`" + path + "` is only a prefix of `" + m->path + "`, and a prefix alone is not a module)";
                        break;
                    }
                }
                ctx.error(unit, import.path->span, message);
                continue;
            }
            if (target == module) {
                ctx.error(unit, import.path->span, "module `" + path + "` cannot import itself");
                continue;
            }
            if (!module->add_import(*target, import.span)) {
                ctx.warning(unit, import.span, "module `" + path + "` is imported more than once");
            }
        }
    }
    detail::ImportCycleFinder(ctx).run();
}

inline void report_unused_imports(AnalysisContext& ctx) {
    if (!ctx.import_use_complete) return;
    for (const ModuleSymbol* module : ctx.symbols.modules()) {
        const SourceUnit* unit = ctx.unit_of(*module);
        if (!unit) continue;
        for (const Import& import : module->imports) {
            if (!import.used && import.module) {
                ctx.warning(*unit, import.span, "unused import `" + import.module->path + "`");
            }
        }
    }
}

} // namespace xenon::semantic