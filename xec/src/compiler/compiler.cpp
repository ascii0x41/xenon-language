#include "compiler/compiler.h"
#include "common/source/source_file_manager.h"
#include "compiler/compilation_result.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "semantic/analyser/analyser.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace xenon::compiler {

    parser::ParserOutput Compiler::parse_source(const std::filesystem::path& source_path) {
        const source::FileID file = source::g_source_file_manager.load(source_path);
        const source::SourceFile& source = source::g_source_file_manager.get(file);

        auto lexed = lexer::Lexer::lex(source);
        if (!lexed) {
            return lexed.error();
        }

        return parser::Parser::parse(lexed.value(), file);
    }

    std::vector<parser::ParserOutput> Compiler::parse_sources() {
        std::vector<parser::ParserOutput> results;
        const std::vector<std::filesystem::path> paths = source_paths();
        results.reserve(paths.size());

        for (const std::filesystem::path& source_path : paths) {
            results.push_back(parse_source(source_path));
        }

        return results;
    }

    std::vector<std::filesystem::path> Compiler::source_paths() const {
        std::vector<std::filesystem::path> paths = config_.project.source_files;
        if (config_.project.target.loaded_environment) {
            const std::filesystem::path& runtime = config_.project.target.loaded_environment->runtime_file;
            if (std::find(paths.begin(), paths.end(), runtime) == paths.end()) paths.push_back(runtime);
        }
        return paths;
    }

    void Compiler::pre_analyse() {}

    semantic::AnalyserOutput Compiler::analyse(const std::vector<parser::ParserOutput>& parser_results,
                                               diagnostics::DiagnosticCollector& diagnostics) {
        semantic::AnalyserInput input;
        input.target = {
            config_.project.target.pointer_width,
            8,
            config_.project.target.null_address
        };
        const std::vector<std::filesystem::path> paths = source_paths();
        input.units.reserve(parser_results.size());
        for (std::size_t i = 0; i < parser_results.size(); ++i) {
            const source::FileID id = source::g_source_file_manager.load(paths[i]);
            const source::SourceFile& source_file = source::g_source_file_manager.get(id);
            input.units.push_back({
                &source_file,
                parser_results[i].value().ast.get()
            });
        }

        semantic::AnalyserResult result = semantic::Analyser::run(input, diagnostics);
        const bool success = result.ok;
        return {std::move(result), diagnostics::DiagnosticCollector{}, success};
    }

    codegen::CodegenOutput Compiler::generate_code() {
        codegen::Output output;
        return output;
    }

    xenon::CompilationResult Compiler::compile() {
        diagnostics::DiagnosticCollector diagnostics;

        auto parser_results = parse_sources();
    
        for (const auto& parser_result : parser_results) {
            if (!parser_result.success()) {
                diagnostics.merge(parser_result.diagnostics());

                return {std::move(diagnostics), false};
            }
        }

        if (diagnostics.has_errors()) {
            return {std::move(diagnostics), false};
        }

        pre_analyse();

        auto analyse_result = analyse(parser_results, diagnostics);

        if (!analyse_result.success()) {
            return {std::move(diagnostics), false};
        }

        if (!build_) return {std::move(diagnostics), true};

        CompilationOutput output;

        auto codegen_result = generate_code();
        if (!codegen_result.success()) {
            diagnostics.merge(codegen_result.diagnostics());

            return {std::move(diagnostics), false};
        }

        return CompilationResult(std::move(output), std::move(diagnostics), true);
    }

} // namespace xenon::compiler
