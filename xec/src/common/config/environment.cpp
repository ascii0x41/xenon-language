#include "common/config/environment.h"

#include "common/config/toml_access.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace xenon::config {

    namespace {

        std::string_view trim(std::string_view text) {
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
                text.remove_prefix(1);
            }
            while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
                text.remove_suffix(1);
            }
            return text;
        }

        std::string collapse_whitespace(std::string_view text) {
            std::string out;
            bool pending_space = false;
            for (const char c : trim(text)) {
                if (std::isspace(static_cast<unsigned char>(c))) {
                    pending_space = true;
                    continue;
                }
                if (pending_space) {
                    out += ' ';
                    pending_space = false;
                }
                out += c;
            }
            return out;
        }

        bool is_ident_start(char c) {
            const auto value = static_cast<unsigned char>(c);
            return (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z') || c == '_';
        }

        bool is_ident_continue(char c) {
            return is_ident_start(c) || (c >= '0' && c <= '9');
        }

        bool valid_array_expression_text(std::string_view expression) {
            if (trim(expression).empty()) {
                return false;
            }
            constexpr std::string_view allowed =
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_"
                "$%.+-*/&|^!~=<>()[]{}?:, '\"\\ \t\r\n";
            return std::all_of(expression.begin(), expression.end(), [allowed](char c) {
                return allowed.find(c) != std::string_view::npos;
            });
        }

        class TypeTextParser {
        public:
            explicit TypeTextParser(std::string_view text) : text_(text) {}

            bool parse() {
                skip_spaces();
                if (!parse_type(0)) {
                    return false;
                }
                skip_spaces();
                return position_ == text_.size();
            }

        private:
            bool parse_type(unsigned depth, bool allow_void = false) {
                if (depth >= 64) {
                    return false;
                }
                skip_spaces();
                if (position_ >= text_.size()) {
                    return false;
                }

                if (text_[position_] == '&' || text_[position_] == '*') {
                    const bool pointer = text_[position_] == '*';
                    ++position_;
                    skip_spaces();
                    const std::size_t saved = position_;
                    if (consume_word("mut")) {
                        skip_spaces();
                    } else {
                        position_ = saved;
                    }
                    return parse_type(depth + 1, pointer);
                }

                if (text_[position_] == '[') {
                    const std::size_t expression_start = ++position_;
                    unsigned nesting = 1;
                    unsigned parentheses = 0;
                    while (position_ < text_.size() && nesting != 0) {
                        const char c = text_[position_++];
                        if (c == '[') {
                            ++nesting;
                        } else if (c == ']') {
                            --nesting;
                        } else if (c == '(') {
                            ++parentheses;
                        } else if (c == ')') {
                            if (parentheses == 0) {
                                return false;
                            }
                            --parentheses;
                        }
                    }
                    if (nesting != 0 || parentheses != 0 ||
                        !valid_array_expression_text(
                            text_.substr(expression_start, position_ - expression_start - 1))) {
                        return false;
                    }
                    return parse_type(depth + 1);
                }

                if (text_[position_] == '%') {
                    ++position_;
                    return consume_identifier();
                }

                const std::size_t first_start = position_;
                if (!consume_identifier()) {
                    return false;
                }
                const std::string_view first = text_.substr(first_start, position_ - first_start);
                static const std::set<std::string_view> builtin_types = {
                    "str", "u8", "u16", "u32", "u64", "usize",
                    "i8", "i16", "i32", "i64", "isize",
                    "f32", "f64", "bool", "rune", "char", "void"
                };
                if (builtin_types.contains(first)) {
                    return first != "void" || allow_void;
                }

                while (true) {
                    skip_spaces();
                    if (position_ >= text_.size() || text_[position_] != '.') {
                        return false;
                    }
                    ++position_;
                    if (position_ < text_.size() && text_[position_] == '%') {
                        ++position_;
                        return consume_identifier();
                    }
                    if (!consume_identifier()) {
                        return false;
                    }
                }
            }

            bool consume_identifier() {
                if (position_ >= text_.size() || !is_ident_start(text_[position_])) {
                    return false;
                }
                ++position_;
                while (position_ < text_.size() && is_ident_continue(text_[position_])) {
                    ++position_;
                }
                return true;
            }

            bool consume_word(std::string_view word) {
                if (!text_.substr(position_).starts_with(word)) {
                    return false;
                }
                const std::size_t end = position_ + word.size();
                if (end < text_.size() && is_ident_continue(text_[end])) {
                    return false;
                }
                position_ = end;
                return true;
            }

            void skip_spaces() {
                while (position_ < text_.size() &&
                       std::isspace(static_cast<unsigned char>(text_[position_]))) {
                    ++position_;
                }
            }

            std::string_view text_;
            std::size_t position_ = 0;
        };

        bool valid_type(std::string_view text) {
            return TypeTextParser(text).parse();
        }

        bool valid_return_type(std::string_view text) {
            return trim(text) == "void" || valid_type(text);
        }

        std::vector<std::string_view> split_top_level(std::string_view text, char delimiter) {
            std::vector<std::string_view> parts;
            unsigned parentheses = 0;
            unsigned brackets = 0;
            std::size_t start = 0;
            for (std::size_t i = 0; i <= text.size(); ++i) {
                const bool at_end = i == text.size();
                if (!at_end) {
                    if (text[i] == '(') {
                        ++parentheses;
                    } else if (text[i] == ')') {
                        if (parentheses == 0) {
                            return {};
                        }
                        --parentheses;
                    } else if (text[i] == '[') {
                        ++brackets;
                    } else if (text[i] == ']') {
                        if (brackets == 0) {
                            return {};
                        }
                        --brackets;
                    }
                }
                if (at_end || (text[i] == delimiter && parentheses == 0 && brackets == 0)) {
                    parts.push_back(trim(text.substr(start, i - start)));
                    start = i + 1;
                }
            }
            if (parentheses != 0 || brackets != 0) {
                return {};
            }
            return parts;
        }

        std::optional<std::size_t> find_top_level_double_colon(std::string_view text) {
            unsigned parentheses = 0;
            unsigned brackets = 0;
            unsigned braces = 0;
            char quote = '\0';
            bool escaped = false;
            for (std::size_t i = 0; i + 1 < text.size(); ++i) {
                const char c = text[i];
                if (quote != '\0') {
                    if (escaped) {
                        escaped = false;
                    } else if (c == '\\') {
                        escaped = true;
                    } else if (c == quote) {
                        quote = '\0';
                    }
                    continue;
                }
                if (c == '"' || c == '\'') {
                    quote = c;
                    continue;
                }
                switch (c) {
                    case '(': ++parentheses; break;
                    case ')': if (parentheses > 0) --parentheses; break;
                    case '[': ++brackets; break;
                    case ']': if (brackets > 0) --brackets; break;
                    case '{': ++braces; break;
                    case '}': if (braces > 0) --braces; break;
                    default: break;
                }
                if (parentheses == 0 && brackets == 0 && braces == 0 &&
                    c == ':' && text[i + 1] == ':') {
                    return i;
                }
            }
            return std::nullopt;
        }

        std::size_t matching_call_close(std::string_view text, std::size_t open) {
            unsigned parentheses = 0;
            unsigned brackets = 0;
            for (std::size_t i = open; i < text.size(); ++i) {
                if (text[i] == '(') {
                    ++parentheses;
                } else if (text[i] == ')') {
                    if (parentheses == 0) {
                        return std::string_view::npos;
                    }
                    if (--parentheses == 0 && brackets == 0) {
                        return i;
                    }
                } else if (text[i] == '[') {
                    ++brackets;
                } else if (text[i] == ']') {
                    if (brackets == 0) {
                        return std::string_view::npos;
                    }
                    --brackets;
                }
            }
            return std::string_view::npos;
        }

        bool valid_name(std::string_view name) {
            if (name.empty()) {
                return false;
            }
            for (const char c : name) {
                if (!is_ident_continue(c)) {
                    return false;
                }
            }
            return is_ident_start(name.front());
        }

        fs::path require_environment_file(const fs::path& directory, std::string_view name,
                                          const fs::path& config_file) {
            const fs::path file = directory / name;
            std::error_code ec;
            if (!fs::is_regular_file(file, ec)) {
                detail::fail(config_file, std::format("required environment file '{}' is missing: {}",
                                                      name, file.string()));
            }
            return file;
        }

    } // namespace

    std::optional<RequiredFn> parse_required_function(std::string_view input, std::string* error) {
        const auto fail = [&](std::string message) -> std::optional<RequiredFn> {
            if (error != nullptr) {
                *error = std::move(message);
            }
            return std::nullopt;
        };

        const std::string_view text = trim(input);
        const std::optional<std::size_t> separator = find_top_level_double_colon(text);
        if (!separator) {
            return fail("expected '::' between the return types and required function name");
        }

        RequiredFn function;
        for (const std::string_view type : split_top_level(text.substr(0, *separator), '|')) {
            if (!valid_return_type(type)) {
                return fail(std::format("'{}' is not a valid Xenon return type spelling", type));
            }
            function.returns.push_back(collapse_whitespace(type));
        }
        if (function.returns.empty()) {
            return fail("missing required function return type");
        }

        const std::string_view declaration = trim(text.substr(*separator + 2));
        const std::size_t open = declaration.find('(');
        if (open == std::string_view::npos) {
            return fail("expected '(' after the required function name");
        }
        const auto path_parts = split_top_level(declaration.substr(0, open), '.');
        if (path_parts.size() < 2) {
            return fail("the function path must contain a module and function name separated by '.'");
        }
        for (const std::string_view part : path_parts) {
            if (!valid_name(part)) {
                return fail(std::format("'{}' is not a valid Xenon identifier", part));
            }
        }
        function.module_path.reserve(path_parts.size() - 1);
        for (std::size_t i = 0; i + 1 < path_parts.size(); ++i) {
            function.module_path.emplace_back(path_parts[i]);
        }
        function.name = std::string(path_parts.back());

        const std::size_t close = matching_call_close(declaration, open);
        if (close == std::string_view::npos) {
            return fail("missing or unbalanced ')' in parameter list");
        }
        const std::string_view params_text = trim(declaration.substr(open + 1, close - open - 1));
        if (!params_text.empty()) {
            std::vector<std::string_view> params = split_top_level(params_text, ',');
            if (!params.empty() && params.back().empty() && params_text.back() == ',') {
                params.pop_back();
            }
            for (const std::string_view parameter : params) {
                const std::optional<std::size_t> parameter_separator =
                    find_top_level_double_colon(parameter);
                if (!parameter_separator) {
                    return fail(std::format("'{}' is not a Xenon parameter declaration", parameter));
                }
                const std::string_view type = trim(parameter.substr(0, *parameter_separator));
                const std::string_view name = trim(parameter.substr(*parameter_separator + 2));
                if (!valid_type(type)) {
                    return fail(std::format("'{}' is not a valid Xenon type spelling", type));
                }
                if (!valid_name(name) && name != "_") {
                    return fail(std::format("'{}' is not a valid Xenon parameter name", name));
                }
                function.params.push_back(collapse_whitespace(type));
            }
        }

        if (!trim(declaration.substr(close + 1)).empty()) {
            return fail("unexpected text after the required function parameter list");
        }
        return function;
    }

    Environment load_environment(const fs::path& environment_dir_in) {
        using namespace detail;

        std::error_code ec;
        const fs::path environment_dir = fs::canonical(environment_dir_in, ec);
        if (ec || !fs::is_directory(environment_dir, ec)) {
            fail(environment_dir_in, "environment directory not found");
        }
        const fs::path file = require_environment_file(environment_dir, "environment.toml",
                                                       environment_dir / "environment.toml");
        const toml::table root = parse_file(file);
        reject_unknown_keys(root, {"name", "required_functions", "required_hooks"}, file, "");

        Environment environment;
        environment.directory = environment_dir;
        environment.name = require_nonempty_string(root, "name", file, "");
        const std::string directory_name = environment_dir.filename().string();
        if (environment.name != directory_name) {
            fail_at(file, *root.get("name"),
                    std::format("environment name '{}' does not match its directory name '{}'",
                                environment.name, directory_name));
        }
        if (environment.name.find_first_not_of(
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") != std::string::npos) {
            fail_at(file, *root.get("name"), "environment name must contain only letters, digits, '_' or '-'");
        }

        const auto required_functions = optional_string_array(root, "required_functions", file, "");
        if (!required_functions) {
            fail_at(file, root, "missing required key 'required_functions'");
        }
        if (required_functions->empty()) {
            fail_at(file, *root.get("required_functions"), "'required_functions' must not be empty");
        }
        for (const std::string& text : *required_functions) {
            std::string reason;
            auto function = parse_required_function(text, &reason);
            if (!function) {
                fail_at(file, *root.get("required_functions"),
                        std::format("invalid required function \"{}\": {}", text, reason));
            }
            environment.required_functions.push_back(std::move(*function));
        }

        const auto hooks = optional_string_array(root, "required_hooks", file, "");
        if (!hooks) {
            fail_at(file, root, "missing required key 'required_hooks'");
        }
        for (const std::string& hook : *hooks) {
            if (hook.empty()) {
                fail_at(file, *root.get("required_hooks"), "'required_hooks' must not contain empty names");
            }
        }
        environment.required_hooks = *hooks;

        environment.runtime_file = require_environment_file(environment_dir, "runtime.xe", file);
        environment.c_runtime_file = require_environment_file(environment_dir, "libruntime.c", file);
        environment.c_header_file = require_environment_file(environment_dir, "libruntime.h", file);
        return environment;
    }

} // namespace xenon::config
