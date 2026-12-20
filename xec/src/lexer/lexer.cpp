#include "lexer/lexer.h"
#include "lexer/lexer_tables.h"

#include <unordered_set>
#include <unordered_map>
#include <string_view>
#include <utility>

namespace xenon::lexer {
namespace {

bool ident_start(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || static_cast<unsigned char>(c) >= 0x80; }
bool ident_continue(char c) { return ident_start(c) || (c >= '0' && c <= '9'); }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool hex(char c) { return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool bin(char c) { return c == '0' || c == '1'; }
bool oct(char c) { return c >= '0' && c <= '7'; }
bool base_digit(char c, NumericBase base) {
    switch (base) {
        case NumericBase::Hex: return hex(c);
        case NumericBase::Binary: return bin(c);
        case NumericBase::Octal: return oct(c);
        case NumericBase::Decimal: return digit(c);
    }
    return false;
}

std::size_t utf8_scalar_width(std::string_view text, std::size_t offset) {
    const auto byte = [&](std::size_t index) {
        return static_cast<unsigned char>(text[index]);
    };
    const unsigned char first = byte(offset);
    if (first < 0x80) return 1;

    std::size_t width = 0;
    if (first >= 0xC2 && first <= 0xDF) width = 2;
    else if (first >= 0xE0 && first <= 0xEF) width = 3;
    else if (first >= 0xF0 && first <= 0xF4) width = 4;
    else return 0;
    if (offset + width > text.size()) return 0;

    for (std::size_t i = 1; i < width; ++i) {
        if ((byte(offset + i) & 0xC0) != 0x80) return 0;
    }
    if (width == 3 && first == 0xE0 && byte(offset + 1) < 0xA0) return 0;
    if (width == 3 && first == 0xED && byte(offset + 1) >= 0xA0) return 0;
    if (width == 4 && first == 0xF0 && byte(offset + 1) < 0x90) return 0;
    if (width == 4 && first == 0xF4 && byte(offset + 1) >= 0x90) return 0;
    return width;
}

const std::unordered_map<std::string_view, TokenKind> keywords = {
 {"module",TokenKind::Module},{"import",TokenKind::Import},{"type",TokenKind::Type},
 {"impl",TokenKind::Impl},{"func",TokenKind::Func},{"let",TokenKind::Let},
 {"static",TokenKind::Static},{"const",TokenKind::Const},{"mut",TokenKind::Mut},
 {"auto",TokenKind::Auto},{"pub",TokenKind::Pub},{"self",TokenKind::Self},
 {"return",TokenKind::Return},{"if",TokenKind::If},{"else",TokenKind::Else},
 {"while",TokenKind::While},{"do",TokenKind::Do},{"in",TokenKind::In},
 {"break",TokenKind::Break},{"continue",TokenKind::Continue},
 {"unsafe",TokenKind::Unsafe},{"extern",TokenKind::Extern},
 {"true",TokenKind::True},{"false",TokenKind::False},{"nullptr",TokenKind::Nullptr}
};

bool builtin(std::string_view s) {
    static const std::unordered_set<std::string_view> names = {
      "str","bool","rune","char","u8","u16","u32","u64","usize",
      "i8","i16","i32","i64","isize","f32","f64"};
    return names.contains(s);
}
bool int_suffix(std::string_view s) {
    static const std::unordered_set<std::string_view> names = {
      "u8","u16","u32","u64","usize","i8","i16","i32","i64","isize"};
    return names.contains(s);
}
bool float_suffix(std::string_view s) { return s == "f32" || s == "f64"; }

} // namespace

Lexer::Lexer(const source::SourceFile& source) : source_(source), text_(source.text()) {}
bool Lexer::is_at_end() const noexcept { return current_ >= text_.size(); }
char Lexer::peek() const noexcept { return is_at_end() ? '\0' : text_[current_]; }
char Lexer::peek_next() const noexcept { return current_ + 1 >= text_.size() ? '\0' : text_[current_+1]; }
char Lexer::peek_at(std::size_t i) const noexcept { return i >= text_.size() ? '\0' : text_[i]; }
char Lexer::advance() noexcept { return is_at_end() ? '\0' : text_[current_++]; }
bool Lexer::match(char c) noexcept { if (peek()!=c) return false; ++current_; return true; }

void Lexer::emit(TokenStream& out, TokenKind kind, std::size_t begin, std::size_t end) {
    out.push_back(Token{kind, source::Span{source_.id(), begin, end}, {}, NumericBase::Decimal, {}, {}});
}

void Lexer::report(std::vector<diagnostics::Diagnostic>& ds, std::size_t begin, std::size_t end, const char* message) {
    ds.push_back(diagnostics::Diagnostic{diagnostics::Severity::error, message,
        source::Span{source_.id(), begin, end < begin ? begin : end}});
}

void Lexer::scan_identifier(TokenStream& out) {
    ++current_; while (ident_continue(peek())) ++current_;
    std::string_view lexeme=text_.substr(start_, current_-start_);
    if (lexeme == "_") emit(out, TokenKind::Underscore, start_, current_);
    else if (keywords.contains(lexeme)) emit(out, keywords.at(lexeme), start_, current_);
    else if (builtin(lexeme)) emit(out, TokenKind::BuiltinType, start_, current_);
    else emit(out, TokenKind::Identifier, start_, current_);
}

void Lexer::scan_sigiled(TokenStream& out, std::vector<diagnostics::Diagnostic>& ds, bool pct) {
    ++current_;
    if (!ident_start(peek())) {
        report(ds,start_,current_, pct ? "A lone '%' is not valid" : "A lone '$' is not valid"); emit(out,TokenKind::Error,start_,current_); return;
    }
    while (ident_continue(peek())) ++current_;
    std::string_view lexeme=text_.substr(start_+1,current_-start_-1);
    if (lexeme.empty()) return;
    const std::string_view sigiled_lexeme = text_.substr(start_, current_ - start_);
    const TokenKind kind = pct ? TokenKind::PctIdent :
        lexeme == "if" ? TokenKind::CtIf :
        lexeme == "else" ? TokenKind::CtElse :
        INTRINSICS.contains(sigiled_lexeme) ? TokenKind::Intrinsic : TokenKind::CtIdent;
    out.push_back(Token{kind,source::Span{source_.id(),start_,current_},{},NumericBase::Decimal,lexeme,{}});
}

void Lexer::scan_number(TokenStream& out, std::vector<diagnostics::Diagnostic>& ds) {
    const std::size_t digit_begin = start_;
    bool invalid = false;
    NumericBase base = NumericBase::Decimal;
    const char prefix = current_ + 1 < text_.size() ? text_[current_ + 1] : '\0';
    const bool base_prefix = text_[start_] == '0' &&
        (prefix == 'x' || prefix == 'X' || prefix == 'b' || prefix == 'B' ||
         prefix == 'o' || prefix == 'O');

    if (base_prefix) {
        const bool uppercase = prefix == 'X' || prefix == 'B' || prefix == 'O';
        ++current_;
        ++current_;
        if (uppercase) {
            report(ds, start_ + 1, start_ + 2, "base prefix must be lowercase");
            invalid = true;
        }
        base = prefix == 'x' || prefix == 'X' ? NumericBase::Hex :
               prefix == 'b' || prefix == 'B' ? NumericBase::Binary : NumericBase::Octal;
    }

    const auto scan_digits = [&](NumericBase digit_base) {
        std::size_t count = 0;
        bool previous_was_digit = false;
        while (!is_at_end()) {
            if (base_digit(peek(), digit_base)) {
                ++count;
                ++current_;
                previous_was_digit = true;
            } else if (peek() == '_') {
                const bool valid_separator = previous_was_digit &&
                    base_digit(peek_next(), digit_base);
                if (!valid_separator && !invalid) {
                    report(ds, current_, current_ + 1, "digit separator must appear between digits");
                    invalid = true;
                }
                ++current_;
                previous_was_digit = false;
            } else {
                break;
            }
        }
        return count;
    };

    if (base_prefix) {
        const std::size_t count = scan_digits(base);
        if (count == 0 && !invalid) {
            report(ds, start_, current_, "Expected digits after numeric base prefix");
            invalid = true;
        }
        const std::size_t digits_end = current_;
        const std::size_t suffix_begin = current_;
        while (ident_continue(peek())) ++current_;
        const std::string_view suffix = text_.substr(suffix_begin, current_ - suffix_begin);
        if (!suffix.empty() && !int_suffix(suffix)) {
            report(ds, suffix_begin, current_, "Unknown integer suffix");
            invalid = true;
        }
        if (invalid) {
            emit(out, TokenKind::Error, start_, current_);
            return;
        }
        out.push_back(Token{TokenKind::IntLiteral,source::Span{source_.id(),start_,current_},
                            {suffix.empty()},base,text_.substr(digit_begin,digits_end-digit_begin),suffix});
        return;
    }

    scan_digits(NumericBase::Decimal);
    bool is_float = false;
    if (peek() == '.' && digit(peek_next())) {
        is_float = true;
        ++current_;
        scan_digits(NumericBase::Decimal);
    } else if (peek() == '.') {
        report(ds, current_, current_ + 1, "float literals require digits after '.'");
        ++current_;
        emit(out, TokenKind::Error, start_, current_);
        return;
    }

    if (peek() == 'e' || peek() == 'E') {
        const std::size_t exponent_start = current_++;
        is_float = true;
        if (peek() == '+' || peek() == '-') ++current_;
        const std::size_t exponent_digits = scan_digits(NumericBase::Decimal);
        if (exponent_digits == 0) {
            report(ds, exponent_start, current_, "Expected exponent digits");
            invalid = true;
        }
    }

    const std::size_t digits_end = current_;
    const std::size_t suffix_begin = current_;
    while (ident_continue(peek())) ++current_;
    const std::string_view suffix = text_.substr(suffix_begin, current_ - suffix_begin);
    if (!suffix.empty()) {
        if (is_float && !float_suffix(suffix)) {
            report(ds, suffix_begin, current_, "Unknown or invalid float suffix");
            invalid = true;
        } else if (!is_float && !int_suffix(suffix)) {
            report(ds, suffix_begin, current_, "Unknown integer suffix");
            invalid = true;
        }
    }
    if (invalid) {
        emit(out, TokenKind::Error, start_, current_);
        return;
    }
    out.push_back(Token{is_float ? TokenKind::FloatLiteral : TokenKind::IntLiteral,
                        source::Span{source_.id(),start_,current_},{suffix.empty()},base,
                        text_.substr(digit_begin,digits_end-digit_begin),suffix});
}

void Lexer::scan_string(TokenStream& out, std::vector<diagnostics::Diagnostic>& ds) {
    while (!is_at_end()) {
        if (peek() == '"') {
            ++current_;
            emit(out,TokenKind::StringLiteral,start_,current_);
            return;
        }
        if (peek() == '\n' || peek() == '\r') {
            report(ds,start_,current_,"Unterminated string literal");
            emit(out,TokenKind::Error,start_,current_);
            return;
        }
        if (peek() == '\\') {
            if (!scan_escape(ds)) {
                while (!is_at_end() && peek() != '"' && peek() != '\n' && peek() != '\r') ++current_;
                if (peek() == '"') ++current_;
                emit(out,TokenKind::Error,start_,current_);
                return;
            }
            continue;
        }
        if (utf8_scalar_width(text_, current_) == 0) {
            report(ds,current_,current_ + 1,"invalid Unicode scalar value in string literal");
            ++current_;
            emit(out,TokenKind::Error,start_,current_);
            return;
        }
        current_ += utf8_scalar_width(text_, current_);
    }
    report(ds,start_,current_,"Unterminated string literal"); emit(out,TokenKind::Error,start_,current_);
}

void Lexer::scan_rune(TokenStream& out, std::vector<diagnostics::Diagnostic>& ds) {
    if (is_at_end() || peek() == '\n' || peek() == '\r') {
        report(ds,start_,current_,"rune literal must contain one Unicode scalar value");
        emit(out,TokenKind::Error,start_,current_);
        return;
    }
    if (peek() == '\'') {
        ++current_;
        report(ds,start_,current_,"rune literal must contain one Unicode scalar value");
        emit(out,TokenKind::Error,start_,current_);
        return;
    }
    bool valid = true;
    if (peek() == '\\') {
        valid = scan_escape(ds);
    } else {
        const std::size_t width = utf8_scalar_width(text_, current_);
        if (width == 0) {
            report(ds,current_,current_ + 1,"invalid Unicode scalar value in rune literal");
            ++current_;
            valid = false;
        } else {
            current_ += width;
        }
    }
    if (!valid) {
        while (!is_at_end() && peek() != '\'' && peek() != '\n' && peek() != '\r') {
            const std::size_t width = utf8_scalar_width(text_, current_);
            current_ += width == 0 ? 1 : width;
        }
        if (peek() == '\'') ++current_;
        emit(out,TokenKind::Error,start_,current_);
        return;
    }
    if (match('\'')) {
        emit(out,TokenKind::RuneLiteral,start_,current_);
        return;
    }
    bool closed = false;
    while (!is_at_end() && peek() != '\'' && peek() != '\n' && peek() != '\r') {
        const std::size_t width = utf8_scalar_width(text_, current_);
        current_ += width == 0 ? 1 : width;
    }
    if (peek() == '\'') {
        ++current_;
        closed = true;
    }
    report(ds,start_,current_,closed ?
        "rune literal must contain exactly one Unicode scalar value" :
        "Unterminated rune literal");
    emit(out,TokenKind::Error,start_,current_);
}

bool Lexer::scan_escape(std::vector<diagnostics::Diagnostic>& ds) {
    const std::size_t escape_start = current_++;
    if (is_at_end()) {
        report(ds,escape_start,current_,"Unterminated escape sequence");
        return false;
    }
    const char escaped = advance();
    if (escaped == 'n' || escaped == 'r' || escaped == 't' || escaped == '0' ||
        escaped == '\\' || escaped == '\'' || escaped == '"') {
        return true;
    }
    if (escaped == 'x') {
        if (!hex(peek()) || !hex(peek_next())) {
            report(ds,escape_start,current_,"Invalid hexadecimal escape");
            return false;
        }
        current_ += 2;
        return true;
    }
    if (escaped == 'u') {
        if (!match('{')) {
            report(ds,escape_start,current_,"Expected '{' after '\\u'");
            return false;
        }
        std::size_t digits = 0;
        std::uint32_t value = 0;
        while (hex(peek())) {
            if (digits < 7) {
                const char c = advance();
                value = value * 16 + static_cast<std::uint32_t>(
                    digit(c) ? c - '0' : (c >= 'a' ? c - 'a' + 10 : c - 'A' + 10));
            } else {
                advance();
            }
            ++digits;
        }
        const bool has_close = match('}');
        if (digits == 0 || digits > 6 || !has_close ||
            value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
            report(ds,escape_start,current_,"Invalid Unicode escape");
            return false;
        }
        return true;
    }
    report(ds,escape_start,current_,"Invalid escape sequence");
    return false;
}

void Lexer::scan(TokenStream& out, std::vector<diagnostics::Diagnostic>& ds) {
    while (is_at_end()) return;
    char c=advance();
    if(c=='$') {
        if(peek()=='[') { ++current_; emit(out,TokenKind::AttributeStart,start_,current_); return; }
        --current_; scan_sigiled(out,ds,false); return;
    }
    if(c=='%') { --current_; scan_sigiled(out,ds,true); return; }
    if(c=='_' && digit(peek())) {
        report(ds,start_,start_+1,"a numeric literal cannot start with '_'");
        while (ident_continue(peek())) ++current_;
        emit(out,TokenKind::Error,start_,current_);
        return;
    }
    if(c=='_' && ident_continue(peek())) { --current_; scan_identifier(out); return; }
    if(ident_start(c)) { --current_; scan_identifier(out); return; }
    if(digit(c)) { --current_; scan_number(out,ds); return; }

    switch(c) {
      case '(': emit(out,TokenKind::LParen,start_,current_); break;
      case ')': emit(out,TokenKind::RParen,start_,current_); break;
      case '{': emit(out,TokenKind::LBrace,start_,current_); break;
      case '}': emit(out,TokenKind::RBrace,start_,current_); break;
      case '[': emit(out,TokenKind::LBracket,start_,current_); break;
      case ']': emit(out,TokenKind::RBracket,start_,current_); break;
      case ',': emit(out,TokenKind::Comma,start_,current_); break;
      case ';': emit(out,TokenKind::Semicolon,start_,current_); break;
      case '?': emit(out,TokenKind::Question,start_,current_); break;
      case '~': emit(out,TokenKind::Tilde,start_,current_); break;
      case '.':
        if (digit(peek())) {
            while (digit(peek()) || peek() == '_') ++current_;
            report(ds,start_,current_,"float literals require digits before '.'");
            emit(out,TokenKind::Error,start_,current_);
        } else {
            emit(out,TokenKind::Dot,start_,current_);
        }
        break;
      case '#': emit(out, TokenKind::HASH, start_, current_); break;
      case ':': if(match(':')) emit(out,TokenKind::ColonColon,start_,current_); else emit(out,TokenKind::Colon,start_,current_); break;
      case '+': if(match('+')) emit(out,TokenKind::PlusPlus,start_,current_); else if(match('=')) emit(out,TokenKind::PlusEq,start_,current_); else emit(out,TokenKind::Plus,start_,current_); break;
      case '-': if(match('>')) emit(out,TokenKind::Arrow,start_,current_); else if(match('-')) emit(out,TokenKind::MinusMinus,start_,current_); else if(match('=')) emit(out,TokenKind::MinusEq,start_,current_); else emit(out,TokenKind::Minus,start_,current_); break;
      case '*': if(match('*')) { if(match('=')) emit(out,TokenKind::DoubleStarEq,start_,current_); else emit(out,TokenKind::DoubleStar,start_,current_); } else if(match('=')) emit(out,TokenKind::StarEq,start_,current_); else emit(out,TokenKind::Star,start_,current_); break;
      // TODO(OPEN-BLOCK-COMMENTS): block comments are undecided in the EBNF; this lexer only skips // lines.
      case '/':
        if(match('*')) {
            report(ds,start_,current_,"block comments are not supported; use // line comments");
            while (!is_at_end()) {
                if (peek() == '*' && peek_next() == '/') {
                    ++current_; ++current_;
                    emit(out,TokenKind::Error,start_,current_);
                    break;
                }
                ++current_;
            }
            if (is_at_end()) emit(out,TokenKind::Error,start_,current_);
        } else if(match('/')) {
            if(peek()=='!') {
                ++current_;
                while(peek()!='\n' && !is_at_end()) ++current_;
                emit(out,TokenKind::DocComment,start_,current_);
            } else {
                while(peek()!='\n' && !is_at_end()) ++current_;
            }
        } else if(match('=')) emit(out,TokenKind::SlashEq,start_,current_);
        else emit(out,TokenKind::Slash,start_,current_);
        break;
      case '=': if(match('=')) emit(out,TokenKind::EqEq,start_,current_); else emit(out,TokenKind::Eq,start_,current_); break;
      case '!': if(match('=')) emit(out,TokenKind::BangEq,start_,current_); else emit(out,TokenKind::Bang,start_,current_); break;
      case '<': if(match('<')) { if(match('=')) emit(out,TokenKind::LessLessEq,start_,current_); else emit(out,TokenKind::LessLess,start_,current_); } else if(match('=')) emit(out,TokenKind::LessEq,start_,current_); else emit(out,TokenKind::Less,start_,current_); break;
      case '>': if(match('>')) { if(match('=')) emit(out,TokenKind::GreaterGreaterEq,start_,current_); else emit(out,TokenKind::GreaterGreater,start_,current_); } else if(match('=')) emit(out,TokenKind::GreaterEq,start_,current_); else emit(out,TokenKind::Greater,start_,current_); break;
      case '&': if(match('&')) emit(out,TokenKind::AmpAmp,start_,current_); else if(match('=')) emit(out,TokenKind::AmpEq,start_,current_); else emit(out,TokenKind::Amp,start_,current_); break;
      case '|': if(match('|')) emit(out,TokenKind::PipePipe,start_,current_); else if(match('=')) emit(out,TokenKind::PipeEq,start_,current_); else emit(out,TokenKind::Pipe,start_,current_); break;
      case '^': if(match('=')) emit(out,TokenKind::CaretEq,start_,current_); else emit(out,TokenKind::Caret,start_,current_); break;
      case '"': scan_string(out,ds); break;
      case '\'': scan_rune(out,ds); break;
      case ' ': case '\t': case '\r': case '\n': break;
      default: report(ds,start_,current_,"Unexpected character"); emit(out,TokenKind::Error,start_,current_); break;
    }

}

result::Result<TokenStream> Lexer::lex(const source::SourceFile& source) {
    Lexer lexer(source);
    auto output=lexer.tokenize();
    std::vector<diagnostics::Diagnostic> ds(output.diagnostics().diagnostics());
    return {std::move(output.value()),std::move(ds),output.success()};
}

result::Output<TokenStream> Lexer::lex_file(const source::SourceFile& source) { Lexer lexer(source); return lexer.tokenize(); }

result::Result<Token> Lexer::next() {
    TokenStream out; std::vector<diagnostics::Diagnostic> ds;
    if(is_at_end()) return {Token{TokenKind::Eof,source::Span{source_.id(),current_,current_},{},NumericBase::Decimal,{},{}},{},true};
    start_=current_; scan(out,ds);
    if(out.empty()) return {diagnostics::Diagnostic{diagnostics::Severity::error,"No token",std::nullopt}};
    if(!ds.empty()) return {std::move(out.front()),std::move(ds),false};
    return {std::move(out.front()),{},true};
}

result::Output<TokenStream> Lexer::tokenize() {
    TokenStream out; std::vector<diagnostics::Diagnostic> ds;
    while(!is_at_end()) { start_=current_; scan(out,ds); }
    out.push_back(Token{TokenKind::Eof,source::Span{source_.id(),current_,current_},{},NumericBase::Decimal,{}, {}});
    diagnostics::DiagnosticCollector collector; for(auto& d:ds) collector.report(std::move(d));
    return {std::move(out),std::move(collector),!collector.has_errors()};
}

} // namespace xenon::lexer
