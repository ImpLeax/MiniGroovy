#include "semantic/symbol_table.hpp"

#include <utility>

namespace minigroovy {

std::string_view symbolKindName(SymbolKind kind) {
    switch (kind) {
        case SymbolKind::Variable: return "variable";
        case SymbolKind::Constant: return "constant";
        case SymbolKind::Array: return "array";
        case SymbolKind::Parameter: return "parameter";
        case SymbolKind::Function: return "function";
        case SymbolKind::Enum: return "enum";
        case SymbolKind::Range: return "range";
    }
    return "?";
}

SymbolTable::SymbolTable() { reset(); }

void SymbolTable::reset() {
    scopes_.assign(1, {});
    symbols_.clear();
    types_.clear();
    functions_.clear();
}

void SymbolTable::openScope() { scopes_.emplace_back(); }

void SymbolTable::closeScope() {
    if (scopes_.size() > 1) scopes_.pop_back();
}

Symbol* SymbolTable::lookup(const std::string& name) const {
    for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
        if (const auto it = scope->find(name); it != scope->end()) return it->second;
    }
    return nullptr;
}

Symbol* SymbolTable::lookupCurrent(const std::string& name) const {
    const auto it = scopes_.back().find(name);
    return it != scopes_.back().end() ? it->second : nullptr;
}

Symbol* SymbolTable::lookupGlobal(const std::string& name) const {
    const auto it = scopes_.front().find(name);
    return it != scopes_.front().end() ? it->second : nullptr;
}

Symbol& SymbolTable::declare(Symbol symbol) {
    Symbol& stored = symbols_.emplace_back(std::move(symbol));
    stored.level = level();
    scopes_.back()[stored.name] = &stored;
    return stored;
}

UserType& SymbolTable::addUserType(UserType type) { return types_.emplace_back(std::move(type)); }

FunctionInfo& SymbolTable::addFunction(FunctionInfo function) {
    return functions_.emplace_back(std::move(function));
}

}  // namespace minigroovy
