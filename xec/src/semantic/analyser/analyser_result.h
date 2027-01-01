#pragma once

// semantic/analyser/analyser_result.h
//
// What one analysis hands back. `context` keeps the type registry, symbol table,
// scopes and side tables alive; tests and later stages read them from there.
// `program` is the typed AST produced by body checking.

#include <memory>
#include <string>
#include <vector>

#include "common/result/result.h"
#include "semantic/analyser/context.h"
#include "semantic/typed_ast/typed_ast.h"

namespace xenon::semantic {

struct AnalyserResult {
    bool ok = false;                          // no error was reported
    size_t error_count = 0;
    std::unique_ptr<AnalysisContext> context;
    tast::Program program;
    std::vector<std::string> passes_run;      // names, in order (skipped passes are absent)
};

using AnalyserOutput = result::Output<AnalyserResult>;

} // namespace xenon::semantic