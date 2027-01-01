#pragma once

#include "codegen/codegen_result.h"
#include "common/config/resolved_configs.h"
#include "semantic/analyser/analyser_result.h"

#include <filesystem>

namespace xenon::codegen {

class CodeGenerator {
public:
    explicit CodeGenerator(const config::ResolvedConfig& config)
        : config_(config) {}

    CodegenOutput generate(const semantic::AnalyserResult& analysed);

private:
    const config::ResolvedConfig& config_;

    bool verify_pointer_width() const;
    bool write_c_source(const std::filesystem::path& output_directory);
    bool compile_environment_c_source(const std::filesystem::path& output_directory);
};

} // namespace xenon::codegen
