#include "common/diagnostics/diagnostic_formatter.h"
#include "common/source/source_file_manager.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "semantic/analyser/analyser.h"

#include <climits>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace xenon;

std::optional<parser::ParserOutput> parse_file(
    const std::filesystem::path& path,
    diagnostics::DiagnosticCollector& diagnostics
) {
    const source::FileID file = source::g_source_file_manager.load(path);
    const source::SourceFile& source = source::g_source_file_manager.get(file);
    auto lexed = lexer::Lexer::lex(source);
    if (!lexed) {
        for (const diagnostics::Diagnostic& diagnostic : lexed.diagnostics()) {
            diagnostics.report(diagnostic);
        }
        return std::nullopt;
    }

    parser::ParserOutput parsed = parser::Parser::parse(lexed.value(), file);
    diagnostics.merge(parsed.diagnostics());
    return parsed;
}

} // namespace

int main(int argc, char* argv[]) {
    if (argc != 2) {
        std::cerr << "usage: xenon-verify file.xe\n";
        return 2;
    }

    try {
        diagnostics::DiagnosticCollector diagnostics;
        const std::filesystem::path source_path = std::filesystem::absolute(argv[1]);
        const std::filesystem::path runtime_path =
            std::filesystem::path(XENON_SOURCE_DIR) / "environments/hosted/runtime.xe";

        std::vector<parser::ParserOutput> parsed_files;
        parsed_files.reserve(2);
        auto parsed_source = parse_file(source_path, diagnostics);
        if (parsed_source) {
            parsed_files.push_back(std::move(*parsed_source));
        }
        auto runtime = parse_file(runtime_path, diagnostics);
        if (runtime) {
            parsed_files.push_back(std::move(*runtime));
        }

        bool success = parsed_source.has_value() && runtime.has_value() &&
                       parsed_files.size() == 2 && !diagnostics.has_errors();
        if (success) {
            semantic::AnalyserInput input;
            input.target = {
                static_cast<unsigned>(sizeof(void*) * CHAR_BIT),
                8,
                0
            };
            const std::vector<std::filesystem::path> paths{source_path, runtime_path};
            input.units.reserve(parsed_files.size());
            for (std::size_t i = 0; i < parsed_files.size(); ++i) {
                const source::FileID file = source::g_source_file_manager.load(paths[i]);
                input.units.push_back({
                    &source::g_source_file_manager.get(file),
                    parsed_files[i].value().ast.get()
                });
            }

            const semantic::AnalyserResult analysis = semantic::Analyser::run(input, diagnostics);
            success = analysis.ok;
        }

        const diagnostics::DiagnosticFormatter formatter;
        const std::string output =
            formatter.format_all(diagnostics, source::g_source_file_manager);
        if (!output.empty()) {
            std::cerr << output << '\n';
        }
        if (success) {
            std::cout << "Verification succeeded: " << source_path << '\n';
            return 0;
        }

        std::cerr << "Verification failed: " << source_path << '\n';
        return 1;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}
