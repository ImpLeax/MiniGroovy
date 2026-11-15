#pragma once

#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "semantic/types.hpp"

namespace minigroovy {

// Вид оголошеного імені.
enum class SymbolKind { Variable, Constant, Array, Parameter, Function, Enum, Range };

std::string_view symbolKindName(SymbolKind kind);

// Параметр функції.
struct Parameter {
    std::string name;
    Type type;  // для параметра-масиву array = true, length = 0
};

// Сигнатура функції.
struct FunctionInfo {
    std::string name;
    Type returnType;  // BaseType::Void для функцій void
    std::vector<Parameter> params;
};

// Запис таблиці імен.
struct Symbol {
    std::string name;
    SymbolKind kind = SymbolKind::Variable;
    Type type;
    int line = 0;
    int column = 0;
    int level = 0;                           // глибина області видимості (0 — глобальна)
    std::string scope;                       // global, main або ім'я функції
    std::optional<Value> value;              // значення константи, відоме під час трансляції
    const UserType* userType = nullptr;      // для Enum і Range
    const FunctionInfo* function = nullptr;  // для Function
    std::string target;                      // ім'я змінної в модулі ПОЛІЗ (може бути перейменованою: x@1)
};

// Таблиця імен з вкладеними областями видимості. Пошук іде від поточної
// (найглибшої) області до глобальної, тому внутрішнє ім'я затінює зовнішнє.
class SymbolTable {
public:
    SymbolTable();

    // Очистити таблицю й залишити лише глобальну область.
    void reset();

    void openScope();
    void closeScope();
    int level() const { return static_cast<int>(scopes_.size()) - 1; }

    Symbol* lookup(const std::string& name) const;         // у всіх видимих областях
    Symbol* lookupCurrent(const std::string& name) const;  // лише в поточній області
    Symbol* lookupGlobal(const std::string& name) const;   // лише в глобальній області

    // Додати ім'я до поточної області. Перевірку повторного оголошення виконує викликач.
    Symbol& declare(Symbol symbol);

    UserType& addUserType(UserType type);
    FunctionInfo& addFunction(FunctionInfo function);

    // Усі оголошення в порядку появи — для друку таблиці імен.
    const std::deque<Symbol>& symbols() const { return symbols_; }

private:
    std::vector<std::unordered_map<std::string, Symbol*>> scopes_;
    // deque не переміщує елементи при додаванні, тому вказівники на них стабільні.
    std::deque<Symbol> symbols_;
    std::deque<UserType> types_;
    std::deque<FunctionInfo> functions_;
};

}  // namespace minigroovy
