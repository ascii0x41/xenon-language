#pragma once

// semantic/symbols/scope.h
//
// Scopes map names to symbols. There are three kinds:
//
//   Global  the `pub` items of every global-scope file (runtime.xe included).
//           Shared by the whole program.
//   File    everything one file declares, private items included. A named module
//           and a global-scope file each have one. Imports live on the
//           ModuleSymbol, not here: unqualified lookup never searches them.
//   Block   the locals (and local constants) of one `{ }`. The function body's
//           outermost block also holds the parameters, so a `let` that reuses a
//           parameter's name is an ordinary redeclaration.
//
// Parent chain: Block -> enclosing Block ... -> File -> Global.
//
// Lookup of an unqualified name walks that chain. The first scope that declares
// the name wins, together with all its overloads; declarations further out are
// hidden, not merged. A name is looked up with its sigil, so `%Point` never finds
// a function called `Point`, and an entry of another sigil is skipped, not a
// hiding declaration.
//
// Redeclaring a name in one scope is an error, except that functions of one name
// form an overload set (DeclareStatus says which rule a rejected function broke).
// The global scope is stricter: any duplicate name across sigils is an error too
// (a type and a function, a type and a constant), and only functions may repeat.
//
// Scopes hold non-owning pointers; SymbolTable owns the symbols. Resolving a
// path (`a.b.f`, `%Type.$X`) is the analyser's job, using these scopes for the
// first segment.

#include <memory>
#include <unordered_map>
#include <vector>

#include "semantic/symbols/symbols.h"

namespace xenon::semantic {

enum class ScopeKind : uint8_t { Global, File, Block };

// What one name means in one scope: a single symbol, or an overload set.
struct ScopeEntry {
    Name name;
    Sigil sigil = Sigil::None;
    Symbol* symbol = nullptr;   // type, constant or local; null for a function set
    OverloadSet functions;      // non-empty when `symbol` is null

    bool is_function_set() const { return symbol == nullptr; }
    // The declaration to point at in a "previously declared here" note.
    const Symbol* first_declaration() const {
        if (symbol) return symbol;
        return functions.empty() ? nullptr : functions.functions().front();
    }
};

class Scope {
public:
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

    ScopeKind kind() const { return kind_; }
    Scope* parent() const { return parent_; }
    // The file this scope belongs to: the File scope's own module, or, for a Block,
    // that of the enclosing File scope. Null for the Global scope.
    const ModuleSymbol* module() const { return module_; }

    // A new block scope inside `parent` (a File or Block scope). The caller owns it
    // for as long as the block is being checked.
    static std::unique_ptr<Scope> make_block(Scope& parent) {
        assert(parent.kind_ != ScopeKind::Global);
        return std::unique_ptr<Scope>(new Scope(ScopeKind::Block, &parent, parent.module_));
    }

    // A type, a constant or a local. (Functions have their own overload below;
    // statics are impl members and modules are not scope items.)
    DeclareResult declare(Symbol& s) {
        assert(s.kind == SymbolKind::Type || s.kind == SymbolKind::Constant || s.kind == SymbolKind::Local);
        if (DeclareResult clash = check_global_clash(s.name, s.sigil()); !clash.ok()) return clash;
        const Key key{s.name, s.sigil()};
        if (auto it = entries_.find(key); it != entries_.end()) {
            return {DeclareStatus::Redeclared, it->second.first_declaration()};
        }
        ScopeEntry& e = entries_[key];
        e.name = s.name;
        e.sigil = s.sigil();
        e.symbol = &s;
        order_.push_back(key);
        return {};
    }

    // A function joins the overload set of its name, or starts one. The signature
    // must already be resolved.
    DeclareResult declare(FunctionSymbol& f) {
        if (DeclareResult clash = check_global_clash(f.name, Sigil::None); !clash.ok()) return clash;
        const Key key{f.name, Sigil::None};
        auto it = entries_.find(key);
        if (it != entries_.end() && it->second.symbol) {
            return {DeclareStatus::Redeclared, it->second.symbol};
        }
        const bool fresh = it == entries_.end();
        ScopeEntry& e = fresh ? entries_[key] : it->second;
        DeclareResult added = e.functions.add(f);
        if (!added.ok()) {
            if (fresh) entries_.erase(key);
            return added;
        }
        if (fresh) {
            e.name = f.name;
            e.sigil = Sigil::None;
            order_.push_back(key);
        }
        return {};
    }

    // This scope only.
    const ScopeEntry* find_local(Name name, Sigil sigil) const {
        auto it = entries_.find(Key{name, sigil});
        return it == entries_.end() ? nullptr : &it->second;
    }

    struct Found {
        const ScopeEntry* entry = nullptr;
        const Scope* scope = nullptr;   // where it was declared
        explicit operator bool() const { return entry != nullptr; }
    };

    // Innermost to outermost; the first scope that declares the name wins.
    Found lookup(Name name, Sigil sigil) const {
        for (const Scope* s = this; s; s = s->parent_) {
            if (const ScopeEntry* e = s->find_local(name, sigil)) return {e, s};
        }
        return {};
    }

    // This scope's entries in declaration order.
    std::vector<const ScopeEntry*> entries() const {
        std::vector<const ScopeEntry*> out;
        out.reserve(order_.size());
        for (const Key& k : order_) out.push_back(&entries_.at(k));
        return out;
    }
    size_t size() const { return order_.size(); }

private:
    friend class ScopeTree;

    struct Key {
        Name name;
        Sigil sigil;
        bool operator==(const Key& other) const {
            return name == other.name && sigil == other.sigil;
        }
    };
    struct KeyHash {
        size_t operator()(const Key& k) const noexcept {
            return k.name.hash() * 31u + static_cast<size_t>(k.sigil);
        }
    };

    Scope(ScopeKind k, Scope* parent, const ModuleSymbol* module) : kind_(k), parent_(parent), module_(module) {}

    // In the global scope a name is taken whatever its sigil.
    DeclareResult check_global_clash(Name name, Sigil own) const {
        if (kind_ != ScopeKind::Global) return {};
        for (Sigil other : {Sigil::None, Sigil::Type, Sigil::Constant}) {
            if (other == own) continue;
            if (const ScopeEntry* e = find_local(name, other)) {
                return {DeclareStatus::Redeclared, e->first_declaration()};
            }
        }
        return {};
    }

    ScopeKind kind_;
    Scope* parent_;
    const ModuleSymbol* module_;
    std::unordered_map<Key, ScopeEntry, KeyHash> entries_;
    std::vector<Key> order_;
};

// Owns the Global scope and one File scope per module. Block scopes are made with
// Scope::make_block and owned by whoever is checking that block.
class ScopeTree {
public:
    ScopeTree() : global_(new Scope(ScopeKind::Global, nullptr, nullptr)) {}
    ScopeTree(const ScopeTree&) = delete;
    ScopeTree& operator=(const ScopeTree&) = delete;

    Scope& global() { return *global_; }
    const Scope& global() const { return *global_; }

    // The scope of one file, created on first use with the Global scope as parent.
    Scope& file(const ModuleSymbol& module) {
        auto it = files_.find(&module);
        if (it == files_.end()) {
            it = files_.emplace(&module, std::unique_ptr<Scope>(new Scope(ScopeKind::File, global_.get(), &module))).first;
        }
        return *it->second;
    }

    // Where a module-level item belongs: a `pub` item of a global-scope file goes to
    // the Global scope, anything else to its own file's scope.
    Scope& scope_for(const Symbol& item) {
        const ModuleSymbol* m = item.module();
        assert(m);
        return (m->is_global_scope() && item.is_pub) ? global() : file(*m);
    }
    DeclareResult declare_item(Symbol& item) { return scope_for(item).declare(item); }
    DeclareResult declare_item(FunctionSymbol& f) { return scope_for(f).declare(f); }

private:
    std::unique_ptr<Scope> global_;
    std::unordered_map<const ModuleSymbol*, std::unique_ptr<Scope>> files_;
};

} // namespace xenon::semantic