#pragma once

// semantic/symbols/symbols.h
//
// Symbols: the named things a program declares. Types (types/) are facts about
// meaning and have no names or members; a Symbol gives a thing a name, an owner
// and a visibility. Scopes (scope.h) map names to symbols.
//
// Rules this file follows
//   * No symbol points at an AST node, and none points at a typed-AST node. The
//     analyser keeps its own side tables (symbol -> declaration, symbol ->
//     tast::Function / tast::Local), so symbols/ depends on types/ only.
//   * SymbolTable owns every symbol. Everything else holds non-owning pointers,
//     which stay valid for the table's lifetime.
//   * One source file is one module. A global-scope file is a module with no
//     path. `Symbol::module()` is the module (file) that *wrote* the declaration,
//     which for an `impl` member is the module of the impl block.
//   * Lifecycle. Declarations are collected before their types are resolved, so
//     some fields (a constant's `type`, a function's `signature`) are filled in by
//     the analyser as passes progress. A symbol must have its signature before it
//     is put into an overload set, because duplicate detection compares it.
//
// Visibility here is the *symbol* rule (private by default, `pub` plus an import
// for another module). Path resolution, import checking and the "a pub item may
// not expose a private type" check belong to the analyser.

#include <cassert>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "common/source/span.h"
#include "semantic/types/const_value.h"
#include "semantic/types/types.h"

namespace xenon::semantic {

struct ModuleSymbol;
struct FunctionSymbol;
struct TypeSymbol;

// ---------------------------------------------------------------------------
// Interned names
// ---------------------------------------------------------------------------

// A handle to an interned string: equality and hashing are pointer operations.
// Names carry no sigil: `%Point` is the name `Point`, `$MAX` is `MAX`.
class Name {
public:
    Name() = default;
    explicit operator bool() const { return text_ != nullptr; }
    std::string_view view() const { return text_ ? std::string_view(*text_) : std::string_view(); }
    const std::string& str() const {
        static const std::string empty;
        return text_ ? *text_ : empty;
    }
    friend bool operator==(Name a, Name b) { return a.text_ == b.text_; }
    friend bool operator!=(Name a, Name b) { return a.text_ != b.text_; }
    size_t hash() const { return std::hash<const void*>{}(text_); }

private:
    friend class NameTable;
    explicit Name(const std::string* text) : text_(text) {}
    const std::string* text_ = nullptr;
};

class NameTable {
public:
    NameTable() = default;
    NameTable(const NameTable&) = delete;
    NameTable& operator=(const NameTable&) = delete;

    Name intern(std::string_view text) {
        auto found = index_.find(text);
        if (found != index_.end()) return Name(found->second);
        storage_.emplace_back(text);
        const std::string* stored = &storage_.back();   // deque: addresses never move
        index_.emplace(std::string_view(*stored), stored);
        return Name(stored);
    }
    // The name if it was ever interned, else an empty Name (nothing can be
    // declared under a name that was never interned).
    Name find(std::string_view text) const {
        auto found = index_.find(text);
        return found == index_.end() ? Name() : Name(found->second);
    }

private:
    std::deque<std::string> storage_;
    std::unordered_map<std::string_view, const std::string*> index_;
};

} // namespace xenon::semantic

template <>
struct std::hash<xenon::semantic::Name> {
    size_t operator()(xenon::semantic::Name n) const noexcept { return n.hash(); }
};

namespace xenon::semantic {

// ---------------------------------------------------------------------------
// Symbols
// ---------------------------------------------------------------------------

enum class SymbolKind : uint8_t { Module, Function, Type, Constant, Static, Local };

// How a name is written in source. Names in different sigil classes never meet in
// a lookup: `%Point` finds only types, `$MAX` only constants, `Point` the rest.
enum class Sigil : uint8_t { None, Type, Constant };

struct Symbol {
    const SymbolKind kind;
    const Name name;
    const bool is_pub;
    const source::Span span;

    Symbol(const Symbol&) = delete;
    Symbol& operator=(const Symbol&) = delete;
    virtual ~Symbol() = default;

    // The module (file) that wrote this declaration.
    const ModuleSymbol* module() const { return module_; }

    virtual Sigil sigil() const {
        switch (kind) {
            case SymbolKind::Type: return Sigil::Type;
            case SymbolKind::Constant: return Sigil::Constant;
            default: return Sigil::None;
        }
    }

    // May code in `from` use this item? Same module: always. Otherwise it must be
    // `pub`, and the module must either be a global-scope file (visible without an
    // import) or be imported by `from`. Members of a type are decided by
    // member_visible_from() instead, because they are also reachable through a
    // value of the type without an import.
    inline bool visible_from(const ModuleSymbol& from) const;

protected:
    Symbol(SymbolKind k, Name n, bool pub, const ModuleSymbol* owner, source::Span s)
        : kind(k), name(n), is_pub(pub), span(s), module_(owner) {}
    const ModuleSymbol* module_;
};

// ---- modules ---------------------------------------------------------------

struct Import {
    const ModuleSymbol* module = nullptr;
    source::Span span{};
    mutable bool used = false;   // set when a path through it resolves; unused imports warn
};

// One source file. A global-scope file has an empty `path`; its non-`pub` items
// are private to it, its `pub` items form the global scope, and its imports apply
// to it alone.
struct ModuleSymbol final : Symbol {
    const std::string path;   // "physics.units"; empty for a global-scope file
    const std::string file;   // as listed in the project, for diagnostics
    std::vector<Import> imports;

    bool is_global_scope() const { return path.empty(); }

    // False if `target` is this module, or already imported (nothing is added).
    bool add_import(const ModuleSymbol& target, source::Span at) {
        if (&target == this || imports_module(target)) return false;
        imports.push_back({&target, at, false});
        return true;
    }
    bool imports_module(const ModuleSymbol& target) const {
        for (const Import& i : imports) {
            if (i.module == &target) return true;
        }
        return false;
    }
    Import* find_import(const ModuleSymbol& target) {
        for (Import& i : imports) {
            if (i.module == &target) return &i;
        }
        return nullptr;
    }
    const Import* find_import(const ModuleSymbol& target) const {
        for (const Import& i : imports) {
            if (i.module == &target) return &i;
        }
        return nullptr;
    }

    ModuleSymbol(Name n, std::string module_path, std::string file_name, source::Span s)
        : Symbol(SymbolKind::Module, n, false, nullptr, s), path(std::move(module_path)), file(std::move(file_name)) {
        module_ = this;
    }
};

inline bool Symbol::visible_from(const ModuleSymbol& from) const {
    if (module_ == &from) return true;
    if (!is_pub || !module_) return false;
    return module_->is_global_scope() || from.imports_module(*module_);
}

// ---- functions -------------------------------------------------------------

struct Parameter {
    Name name;
    const Type* type = nullptr;
    bool is_mut = false;   // not part of the signature
    source::Span span{};
};

struct FunctionAttributes {
    bool noreturn = false;                  // $[noreturn]
    std::optional<std::string> link_name;   // $[link_name("...")], extern functions only
};

// A function, method or static function. `signature` and `return_type` are filled
// in once the types of the declaration are resolved, and before the function goes
// into an overload set.
struct FunctionSymbol final : Symbol {
    Signature signature;                  // parameters exclude the receiver
    const Type* return_type = nullptr;    // void when omitted
    std::vector<Parameter> parameters;    // same length as signature.parameters
    bool receiver_is_mut = false;         // `mut self` (not part of the signature)
    bool is_extern = false;
    bool is_static = false;               // `static func` in an impl
    FunctionAttributes attributes;
    const TypeSymbol* owner_type = nullptr;   // null for a free function

    bool is_method() const { return signature.receiver != ReceiverForm::None; }
    bool has_value_receiver() const { return signature.receiver == ReceiverForm::Value; }
    bool has_reference_receiver() const {
        return signature.receiver == ReceiverForm::Ref || signature.receiver == ReceiverForm::RefMut;
    }
    // The linker name of an extern function.
    std::string link_symbol() const {
        return attributes.link_name ? *attributes.link_name : std::string(name.view());
    }

    FunctionSymbol(Name n, bool pub, const ModuleSymbol* owner, source::Span s)
        : Symbol(SymbolKind::Function, n, pub, owner, s) {}
};

// ---- constants, statics, locals -------------------------------------------

enum class ConstState : uint8_t { Unevaluated, Evaluating, Evaluated, Failed };

// `const T :: $NAME = expr;` at module level, in an impl (`%Type.$NAME`) or in a
// function body. A constant is a value, never a place. Evaluation is lazy, so a
// constant may be used before its declaration; reaching one that is `Evaluating`
// is a cycle.
struct ConstantSymbol final : Symbol {
    const bool is_compile_time;
    const Type* type = nullptr;               // declared; null until resolved
    ConstState state = ConstState::Unevaluated;
    std::optional<ConstValue> value;          // set when `state == Evaluated`
    const TypeSymbol* owner_type = nullptr;   // set for an impl constant

    ConstantSymbol(Name n, bool pub, const ModuleSymbol* owner, source::Span s, bool compile_time)
        : Symbol(SymbolKind::Constant, n, pub, owner, s), is_compile_time(compile_time) {}

    Sigil sigil() const override { return is_compile_time ? Sigil::Constant : Sigil::None; }
};

// `[pub] static [mut] T :: name = expr;` inside an impl. A place with static
// storage; its initializer is a constant expression evaluated at compile time.
struct StaticSymbol final : Symbol {
    const Type* type = nullptr;
    bool is_mut = false;
    ConstState state = ConstState::Unevaluated;
    std::optional<ConstValue> initial_value;
    const TypeSymbol* owner_type = nullptr;

    StaticSymbol(Name n, bool pub, const ModuleSymbol* owner, source::Span s)
        : Symbol(SymbolKind::Static, n, pub, owner, s) {}
};

enum class LocalKind : uint8_t { Let, Parameter, LoopVariable };

// A binding inside a function: `let`, a parameter (including `self`) or a loop
// variable. Never `pub`.
struct LocalSymbol final : Symbol {
    LocalKind local_kind;
    const Type* type = nullptr;
    bool is_mutable = false;

    LocalSymbol(Name n, LocalKind k, const ModuleSymbol* owner, source::Span s)
        : Symbol(SymbolKind::Local, n, false, owner, s), local_kind(k) {}
};

// ---------------------------------------------------------------------------
// Overload sets and declaration results
// ---------------------------------------------------------------------------

enum class DeclareStatus : uint8_t {
    Ok,
    Redeclared,          // the name is already taken in this scope or type
    DuplicateSignature,  // same name and identical signature in one overload set
    ExternOverload,      // an extern function cannot be overloaded
    ExternMember,        // an extern function cannot be a member of an impl
    MixedReceivers,      // by-value and reference receivers under one method name
    ExtensionClash,      // the name exists in an impl from a different module
    FieldClash,          // the name is a field of the type
};

struct DeclareResult {
    DeclareStatus status = DeclareStatus::Ok;
    const Symbol* existing = nullptr;   // the earlier declaration, where there is one
    bool ok() const { return status == DeclareStatus::Ok; }
};

// The functions sharing one name in one scope (or, for members, one type).
// Declaration order is kept, but never used to choose between overloads.
class OverloadSet {
public:
    const std::vector<FunctionSymbol*>& functions() const { return functions_; }
    bool empty() const { return functions_.empty(); }
    size_t size() const { return functions_.size(); }

    DeclareResult add(FunctionSymbol& f) {
        for (const FunctionSymbol* g : functions_) {
            if (g->is_extern || f.is_extern) return {DeclareStatus::ExternOverload, g};
        }
        for (const FunctionSymbol* g : functions_) {
            if (g->signature == f.signature) return {DeclareStatus::DuplicateSignature, g};
        }
        for (const FunctionSymbol* g : functions_) {
            const bool both_methods = g->is_method() && f.is_method();
            if (both_methods && g->has_value_receiver() != f.has_value_receiver()) {
                return {DeclareStatus::MixedReceivers, g};
            }
        }
        functions_.push_back(&f);
        return {};
    }

private:
    std::vector<FunctionSymbol*> functions_;
};

// ---------------------------------------------------------------------------
// Type symbols and their members
// ---------------------------------------------------------------------------

// What one name means inside a type: its functions (methods and static functions,
// told apart by their receiver form), or one constant, or one static. Fields and
// members share one namespace; fields live on the StructType.
struct Member {
    enum class Kind : uint8_t { Functions, Constant, Static };

    Name name;
    Kind kind = Kind::Functions;
    const ModuleSymbol* module = nullptr;   // the module whose impl introduced the name
    OverloadSet functions;                  // Kind::Functions
    ConstantSymbol* constant = nullptr;     // Kind::Constant
    StaticSymbol* static_binding = nullptr; // Kind::Static
    bool is_pub = false;                    // Constant, Static; for Functions see each function

    // Methods only / static functions only, in declaration order.
    std::vector<FunctionSymbol*> methods() const {
        std::vector<FunctionSymbol*> out;
        for (FunctionSymbol* f : functions.functions()) {
            if (f->is_method()) out.push_back(f);
        }
        return out;
    }
    std::vector<FunctionSymbol*> static_functions() const {
        std::vector<FunctionSymbol*> out;
        for (FunctionSymbol* f : functions.functions()) {
            if (!f->is_method()) out.push_back(f);
        }
        return out;
    }
};

// A user-defined type: wraps the Type and owns its member tables. Declare members
// after the struct is complete, so a clash with a field can be seen.
struct TypeSymbol final : Symbol {
    StructType* type;

    TypeSymbol(Name n, bool pub, const ModuleSymbol* owner, StructType* t, source::Span s)
        : Symbol(SymbolKind::Type, n, pub, owner, s), type(t) {}

    // Every declare_* returns Ok or the first rule broken. Rules, in order:
    //   * an extern function cannot be a member (ExternMember)
    //   * a name may not be a field (FieldClash)
    //   * a name from a different module's impl is an error where the second is
    //     declared; overload sets never span modules (ExtensionClash)
    //   * a name is either functions, one constant or one static (Redeclared)
    //   * within functions: ExternOverload, DuplicateSignature, MixedReceivers
    DeclareResult declare_function(FunctionSymbol& f) {
        if (f.is_extern) return {DeclareStatus::ExternMember, nullptr};
        if (DeclareResult clash = check_name(f.name, f.module()); !clash.ok()) return clash;
        Member& m = members_[f.name];
        const bool fresh = !m.name;
        if (!fresh && m.kind != Member::Kind::Functions) return {DeclareStatus::Redeclared, existing_symbol(m)};
        DeclareResult added = m.functions.add(f);
        if (!added.ok()) return added;
        if (fresh) {
            m.name = f.name;
            m.kind = Member::Kind::Functions;
            m.module = f.module();
            order_.push_back(f.name);
        }
        return {};
    }
    DeclareResult declare_constant(ConstantSymbol& c) {
        if (DeclareResult clash = check_name(c.name, c.module()); !clash.ok()) return clash;
        if (auto it = members_.find(c.name); it != members_.end()) {
            return {DeclareStatus::Redeclared, existing_symbol(it->second)};
        }
        Member& m = members_[c.name];
        m.name = c.name;
        m.kind = Member::Kind::Constant;
        m.module = c.module();
        m.constant = &c;
        m.is_pub = c.is_pub;
        order_.push_back(c.name);
        return {};
    }
    DeclareResult declare_static(StaticSymbol& s) {
        if (DeclareResult clash = check_name(s.name, s.module()); !clash.ok()) return clash;
        if (auto it = members_.find(s.name); it != members_.end()) {
            return {DeclareStatus::Redeclared, existing_symbol(it->second)};
        }
        Member& m = members_[s.name];
        m.name = s.name;
        m.kind = Member::Kind::Static;
        m.module = s.module();
        m.static_binding = &s;
        m.is_pub = s.is_pub;
        order_.push_back(s.name);
        return {};
    }

    const Member* find_member(Name n) const {
        auto it = members_.find(n);
        return it == members_.end() ? nullptr : &it->second;
    }
    // Members in the order their names were first declared.
    std::vector<const Member*> members() const {
        std::vector<const Member*> out;
        out.reserve(order_.size());
        for (Name n : order_) out.push_back(&members_.at(n));
        return out;
    }

    // Can code in `from` use member `m`? The writer's own module always can. Any
    // other module needs the member to be `pub`; a member of the type's own impl is
    // then reachable through a value of the type without an import, while an
    // extension member also needs `from` to import the extension's module.
    bool member_visible_from(const Member& m, const FunctionSymbol* fn, const ModuleSymbol& from) const {
        if (m.module == &from) return true;
        const bool is_pub_member = fn ? fn->is_pub : m.is_pub;
        if (!is_pub_member) return false;
        if (m.module == module()) return true;
        return m.module && from.imports_module(*m.module);
    }

private:
    DeclareResult check_name(Name n, const ModuleSymbol* writer) const {
        if (type->is_complete() && type->find_field(n.view())) return {DeclareStatus::FieldClash, nullptr};
        if (auto it = members_.find(n); it != members_.end() && it->second.module != writer) {
            return {DeclareStatus::ExtensionClash, existing_symbol(it->second)};
        }
        return {};
    }
    static const Symbol* existing_symbol(const Member& m) {
        switch (m.kind) {
            case Member::Kind::Functions:
                return m.functions.empty() ? nullptr : m.functions.functions().front();
            case Member::Kind::Constant: return m.constant;
            case Member::Kind::Static: return m.static_binding;
        }
        return nullptr;
    }

    std::unordered_map<Name, Member> members_;
    std::vector<Name> order_;
};

// ---------------------------------------------------------------------------
// The table that owns everything
// ---------------------------------------------------------------------------

class SymbolTable {
public:
    SymbolTable() = default;
    SymbolTable(const SymbolTable&) = delete;
    SymbolTable& operator=(const SymbolTable&) = delete;

    Name intern(std::string_view text) { return names_.intern(text); }
    Name find_name(std::string_view text) const { return names_.find(text); }

    // A named module, or nullptr if a module with this path already exists (the
    // caller reports two files declaring one module).
    ModuleSymbol* add_module(std::string path, std::string file, source::Span span) {
        assert(!path.empty());
        if (modules_by_path_.count(path)) return nullptr;
        ModuleSymbol& m = create<ModuleSymbol>(intern(path), path, std::move(file), span);
        modules_by_path_.emplace(std::move(path), &m);
        modules_.push_back(&m);
        return &m;
    }
    // A global-scope file: a module with no path. Any number may exist.
    ModuleSymbol& add_global_scope_file(std::string file, source::Span span) {
        ModuleSymbol& m = create<ModuleSymbol>(intern(file), std::string(), std::move(file), span);
        modules_.push_back(&m);
        return m;
    }
    ModuleSymbol* find_module(std::string_view path) const {
        auto it = modules_by_path_.find(std::string(path));
        return it == modules_by_path_.end() ? nullptr : it->second;
    }
    // Every module and global-scope file, in the order added.
    const std::vector<ModuleSymbol*>& modules() const { return modules_; }

    // A type symbol for a struct created with TypeRegistry::create_struct.
    TypeSymbol& add_type(std::string_view simple_name, bool is_pub, const ModuleSymbol& owner, StructType* type,
                         source::Span span) {
        TypeSymbol& t = create<TypeSymbol>(intern(simple_name), is_pub, &owner, type, span);
        by_type_.emplace(type, &t);
        return t;
    }
    // The symbol for a user-defined type; nullptr for anything else.
    const TypeSymbol* type_symbol(const Type* type) const {
        auto it = by_type_.find(type);
        return it == by_type_.end() ? nullptr : it->second;
    }
    TypeSymbol* type_symbol(const Type* type) {
        auto it = by_type_.find(type);
        return it == by_type_.end() ? nullptr : it->second;
    }

    FunctionSymbol& add_function(std::string_view n, bool is_pub, const ModuleSymbol& owner, source::Span span) {
        return create<FunctionSymbol>(intern(n), is_pub, &owner, span);
    }
    ConstantSymbol& add_constant(std::string_view n, bool is_pub, const ModuleSymbol& owner, source::Span span,
                                 bool compile_time = true) {
        return create<ConstantSymbol>(intern(n), is_pub, &owner, span, compile_time);
    }
    StaticSymbol& add_static(std::string_view n, bool is_pub, const ModuleSymbol& owner, source::Span span) {
        return create<StaticSymbol>(intern(n), is_pub, &owner, span);
    }
    LocalSymbol& add_local(std::string_view n, LocalKind k, const ModuleSymbol& owner, source::Span span) {
        return create<LocalSymbol>(intern(n), k, &owner, span);
    }

    size_t symbol_count() const { return symbols_.size(); }

private:
    template <class S, class... Args>
    S& create(Args&&... args) {
        auto owned = std::make_unique<S>(std::forward<Args>(args)...);
        S& ref = *owned;
        symbols_.push_back(std::move(owned));
        return ref;
    }

    NameTable names_;
    std::vector<std::unique_ptr<Symbol>> symbols_;
    std::vector<ModuleSymbol*> modules_;
    std::unordered_map<std::string, ModuleSymbol*> modules_by_path_;
    std::unordered_map<const Type*, TypeSymbol*> by_type_;
};

} // namespace xenon::semantic