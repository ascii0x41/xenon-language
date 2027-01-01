#pragma once

// semantic/analyser/analyser.h
//
// The analyser is a fixed pipeline of passes over one shared AnalysisContext.
//
//   collection (analyser/passes/)
//     1 declare_modules          one ModuleSymbol per file
//     2 resolve_imports          imports, missing modules, import cycles
//     3 declare_items            types and constants get symbols; impls and
//                                functions are queued
//     4 resolve_constants        declared constant types
//     5 resolve_struct_fields    field types, layout attribute, completion
//     6 collect_impls            members of each type
//     7 declare_functions        module-level functions into overload sets
//
//     8 evaluate_constants       lazy constant evaluator, cycle detection
//     9 create_function_shells   typed AST function declarations
//    10 check_bodies             expression checker -> typed AST (tast::Program)
//    11 report_unused_imports    needs every path use, so it runs last
//
// A pass reports errors through the context and never throws. Passes tolerate
// partially resolved symbols so one run reports as much as it can; unresolved
// things become the Error type, which absorbs follow-on complaints. A custom
// pipeline can opt out of running a pass after earlier errors.

#include <vector>

#include "semantic/analyser/analyser_result.h"
#include "semantic/analyser/body_checker.h"
#include "semantic/analyser/const_eval.h"
#include "semantic/analyser/passes/declarations.h"
#include "semantic/analyser/passes/modules.h"

namespace xenon::semantic {

struct Pass {
    const char* name;
    void (*run)(AnalysisContext&);
    bool run_after_errors;   // false: skipped once any error has been reported
};

inline const std::vector<Pass>& collection_passes() {
    static const std::vector<Pass> passes = {
        {"declare_modules", declare_modules, true},
        {"resolve_imports", resolve_imports, true},
        {"declare_items", declare_items, true},
        {"install_constant_evaluator", install_constant_evaluator, true},
        {"resolve_constants", resolve_constants, true},
        {"resolve_struct_fields", resolve_struct_fields, true},
        {"collect_impls", collect_impls, true},
        {"declare_functions", declare_functions, true},
        {"evaluate_constants", evaluate_constants, true},
        {"create_function_shells", create_function_shells, true},
        {"check_bodies", check_bodies, true},
        {"report_unused_imports", report_unused_imports, true},
    };
    return passes;
}

class Analyser {
public:
    // Runs the default pipeline.
    static AnalyserResult run(const AnalyserInput& input, diagnostics::DiagnosticCollector& sink) {
        return run(input, sink, collection_passes());
    }

    static AnalyserResult run(const AnalyserInput& input, diagnostics::DiagnosticCollector& sink, const std::vector<Pass>& passes) {
        AnalyserResult result;
        result.context = std::make_unique<AnalysisContext>(input, sink);
        AnalysisContext& ctx = *result.context;
        for (const Pass& pass : passes) {
            if (ctx.has_errors() && !pass.run_after_errors) continue;
            pass.run(ctx);
            result.passes_run.emplace_back(pass.name);
        }
        result.program = std::move(ctx.program);
        result.error_count = ctx.error_count();
        result.ok = !ctx.has_errors();
        return result;
    }
};

} // namespace xenon::semantic
