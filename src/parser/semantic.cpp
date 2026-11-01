// Семантичні дії синтаксичного аналізатора: таблиця імен і перевірка типів.
// У першому проході failSem() нічого не робить, тому кожна дія після виклику
// failSem() повертає безпечне типове значення.

#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <utility>

#include "parser/parser.hpp"

namespace minigroovy {

namespace {

bool isZero(const Value& value) {
    if (const auto* i = std::get_if<std::int64_t>(&value)) return *i == 0;
    if (const auto* d = std::get_if<double>(&value)) return *d == 0.0;
    return false;
}

}  // namespace

// ---------------------------------------------------------------------------
// Таблиця імен
// ---------------------------------------------------------------------------

// Додати ім'я до поточної області видимості. Повторне оголошення в тій самій
// області — помилка; у вкладеній області ім'я затінює зовнішнє.
Symbol* Parser::declare(const Token& name, SymbolKind kind, const Type& type) {
    if (const Symbol* existing = symbols_.lookupCurrent(name.lexeme)) {
        failSem(name, std::format("'{}' is already declared in this scope (line {})", name.lexeme, existing->line));
        return nullptr;
    }
    Symbol symbol;
    symbol.name = name.lexeme;
    symbol.kind = kind;
    symbol.type = type;
    symbol.line = name.line;
    symbol.column = name.column;
    if (symbols_.level() == 0) {
        symbol.scope = "global";
    } else {
        symbol.scope = currentFunction_ != nullptr ? currentFunction_->name : "main";
    }
    return &symbols_.declare(std::move(symbol));
}

// Пошук імені від поточної області до глобальної.
Symbol* Parser::findSymbol(const Token& name) {
    Symbol* symbol = symbols_.lookup(name.lexeme);
    if (symbol == nullptr) failSem(name, std::format("'{}' is not declared", name.lexeme));
    return symbol;
}

// Користувацькі типи оголошуються лише на глобальному рівні.
Type Parser::resolveTypeName(const Token& name) {
    const Symbol* symbol = symbols_.lookupGlobal(name.lexeme);
    if (symbol == nullptr) {
        failSem(name, std::format("type '{}' is not declared", name.lexeme));
        return Type{};
    }
    if (symbol->kind != SymbolKind::Enum && symbol->kind != SymbolKind::Range) {
        failSem(name, std::format("'{}' is not a type", name.lexeme));
        return Type{};
    }
    return symbol->type;
}

// ---------------------------------------------------------------------------
// Функції
// ---------------------------------------------------------------------------

const FunctionInfo* Parser::makeFunction(const std::string& name, const Type& returnType,
                                         const std::vector<ParamDecl>& params) {
    FunctionInfo function{name, returnType, {}};
    for (const ParamDecl& param : params) {
        function.params.push_back({param.name->lexeme, param.type});
    }
    const FunctionInfo* stored = &symbols_.addFunction(std::move(function));
    functions_[name] = stored;
    return stored;
}

// Сигнатура функції за ім'ям у виклику. Функцію можна викликати до її
// оголошення: тоді сигнатура читається із заголовка, знайденого першим проходом.
const FunctionInfo* Parser::findFunction(const Token& name) {
    if (const Symbol* symbol = symbols_.lookup(name.lexeme)) {
        if (symbol->kind != SymbolKind::Function) {
            failSem(name, std::format("'{}' is not a function", name.lexeme));
            return nullptr;
        }
        return symbol->function;
    }
    if (const auto it = functions_.find(name.lexeme); it != functions_.end()) return it->second;

    const auto header = functionHeaders_.find(name.lexeme);
    if (header == functionHeaders_.end()) {
        failSem(name, std::format("function '{}' is not declared", name.lexeme));
        return nullptr;
    }
    // Тимчасово переходимо до заголовка функції та розбираємо тип результату й параметри.
    const std::size_t savedRow = std::exchange(numRow_, header->second);
    std::ostream* savedTrace = std::exchange(trace_, nullptr);
    const Type returnType = parseReturnType();
    parseToken(TokenType::Id);
    parseToken(TokenType::Paren, "(");
    std::vector<ParamDecl> params;
    if (!at(TokenType::Paren, ")")) params = parseParamList();
    numRow_ = savedRow;
    trace_ = savedTrace;
    return makeFunction(name.lexeme, returnType, params);
}

const FunctionInfo* Parser::declareFunction(const Token& name, const Type& returnType,
                                            const std::vector<ParamDecl>& params) {
    const FunctionInfo* function = nullptr;
    if (const auto it = functions_.find(name.lexeme); it != functions_.end()) {
        function = it->second;  // сигнатуру вже прочитано під час виклику вище за текстом
    } else {
        function = makeFunction(name.lexeme, returnType, params);
    }
    if (Symbol* symbol = declare(name, SymbolKind::Function, returnType)) symbol->function = function;
    return function;
}

void Parser::checkArguments(const FunctionInfo& function, const Token& name, const std::vector<ExprInfo>& args) {
    if (args.size() != function.params.size()) {
        failSem(name, std::format("function '{}' expects {} argument(s) but {} were given", name.lexeme,
                                  function.params.size(), args.size()));
        return;
    }
    for (std::size_t i = 0; i < args.size(); ++i) {
        const Type& param = function.params[i].type;
        const std::string what = std::format("argument {} of '{}'", i + 1, name.lexeme);
        if (!param.array) {
            checkAssignable(param, args[i], what);
        } else if (!args[i].type.array || !sameElementType(param, args[i].type)) {
            // Масив передається без копіювання, тому тип елементів має збігатися точно.
            failSem(*args[i].token,
                    std::format("{}: expected {} but found {}", what, typeName(param), typeName(args[i].type)));
        }
    }
}

// ---------------------------------------------------------------------------
// Операнди виразів
// ---------------------------------------------------------------------------

// Змінна, параметр, константа або масив, записані у виразі за іменем.
ExprInfo Parser::nameValue(const Token& name) {
    const Symbol* symbol = findSymbol(name);
    if (symbol == nullptr) return {Type{}, {}, false, &name};
    if (symbol->kind == SymbolKind::Function) {
        failSem(name, std::format("function '{}' is used without a call", name.lexeme));
    } else if (symbol->kind == SymbolKind::Enum || symbol->kind == SymbolKind::Range) {
        failSem(name, std::format("type '{}' cannot be used as a value", name.lexeme));
    }
    return {symbol->type, symbol->value, false, &name};
}

// Елемент масиву a[index].
ExprInfo Parser::elementValue(const Token& name, const ExprInfo& index) {
    const Symbol* symbol = findSymbol(name);
    if (symbol == nullptr) return {Type{}, {}, false, &name};
    if (!symbol->type.array) {
        failSem(name, std::format("'{}' is not an array", name.lexeme));
        return {Type{}, {}, false, &name};
    }
    checkIndex(index);
    Type element = symbol->type;
    element.array = false;
    element.length = 0;
    return {element, {}, false, &name};
}

// Значення перелічення E.X.
ExprInfo Parser::enumValue(const Token& typeName, const Token& itemName) {
    const Symbol* symbol = symbols_.lookupGlobal(typeName.lexeme);
    if (symbol == nullptr || symbol->kind != SymbolKind::Enum) {
        failSem(typeName, std::format("'{}' is not an enum type", typeName.lexeme));
        return {Type{}, {}, false, &typeName};
    }
    const UserType* type = symbol->userType;
    for (std::size_t i = 0; i < type->items.size(); ++i) {
        if (type->items[i] == itemName.lexeme) {
            return {symbol->type, EnumItem{type, static_cast<int>(i)}, true, &typeName};
        }
    }
    failSem(itemName, std::format("enum '{}' has no item '{}'", type->name, itemName.lexeme));
    return {Type{}, {}, false, &typeName};
}

// Цілий літерал. 2147483648 допустимий лише одразу після унарного мінуса.
std::int64_t Parser::intLiteral(const Token& token, bool negated) {
    const std::int64_t value = std::stoll(token.lexeme);
    constexpr std::int64_t kMax = std::numeric_limits<std::int32_t>::max();
    if (value > kMax && !(negated && value == kMax + 1)) {
        failSem(token, std::format("integer constant {} is out of range for int", token.lexeme));
    }
    return value;
}

// Константа final цілого типу з відомим значенням — для довжини масиву й меж діапазону.
std::int64_t Parser::knownIntConstant(const Token& name, std::string_view what) {
    const Symbol* symbol = findSymbol(name);
    if (symbol == nullptr) return 0;
    const std::int64_t* value = nullptr;
    if (symbol->kind == SymbolKind::Constant && isIntegral(symbol->type) && symbol->value) {
        value = std::get_if<std::int64_t>(&*symbol->value);
    }
    if (value == nullptr) {
        failSem(name, std::format("{} '{}' must be a final int constant initialized by a literal", what,
                                  name.lexeme));
        return 0;
    }
    return *value;
}

// ---------------------------------------------------------------------------
// Оператори
// ---------------------------------------------------------------------------

// Тип результату бінарного оператора; невідповідність типів — помилка.
ExprInfo Parser::binary(const ExprInfo& left, const Token& op, const ExprInfo& right) {
    const std::optional<Type> result = binaryResult(op.lexeme, left.type, right.type);
    if (!result) {
        failSem(op, std::format("operator '{}' cannot be applied to {} and {}", op.lexeme, typeName(left.type),
                                typeName(right.type)));
        return {Type{}, {}, false, left.token};
    }
    if (op.lexeme == "/" && right.value && isZero(*right.value)) failSem(op, "division by zero");
    return {*result, {}, false, left.token};
}

// Тип результату унарного оператора. Мінус перед відомим значенням дає відоме значення.
ExprInfo Parser::unary(const Token& op, const ExprInfo& operand) {
    const std::optional<Type> result = unaryResult(op.lexeme, operand.type);
    if (!result) {
        failSem(op, std::format("operator '{}' cannot be applied to {}", op.lexeme, typeName(operand.type)));
        return {Type{}, {}, false, &op};
    }
    ExprInfo info{*result, {}, false, &op};
    if (op.lexeme == "-" && operand.value) {
        if (const auto* i = std::get_if<std::int64_t>(&*operand.value)) {
            info.value = -*i;
        } else if (const auto* d = std::get_if<double>(&*operand.value)) {
            info.value = -*d;
        }
        info.literal = operand.literal && info.value.has_value();
    }
    return info;
}

// ---------------------------------------------------------------------------
// Перевірки
// ---------------------------------------------------------------------------

// Сумісність типу значення з місцем запису та належність діапазону.
void Parser::checkAssignable(const Type& to, const ExprInfo& from, const std::string& what) {
    if (!canAssign(to, from.type)) {
        failSem(*from.token, std::format("{}: cannot convert {} to {}", what, typeName(from.type), typeName(to)));
        return;
    }
    checkRange(to, from, what);
}

// Значення, відоме під час трансляції, має належати діапазонному типу.
// Невідоме значення перевіряється під час виконання.
void Parser::checkRange(const Type& to, const ExprInfo& from, const std::string& what) {
    if (to.base != BaseType::Range || to.array || to.user == nullptr || !from.value) return;
    const auto* value = std::get_if<std::int64_t>(&*from.value);
    if (value != nullptr && (*value < to.user->low || *value > to.user->high)) {
        failSem(*from.token, std::format("{}: value {} is out of range {}..{} of type '{}'", what, *value,
                                         to.user->low, to.user->high, to.user->name));
    }
}

void Parser::checkCondition(const ExprInfo& condition, std::string_view construct) {
    if (condition.type.array || condition.type.base != BaseType::Boolean) {
        failSem(*condition.token, std::format("condition of '{}' must be boolean, found {}", construct,
                                              typeName(condition.type)));
    }
}

void Parser::checkIndex(const ExprInfo& index) {
    if (!isIntegral(index.type)) {
        failSem(*index.token, std::format("array index must be int, found {}", typeName(index.type)));
    }
}

// Мітка case: тип селектора, належність діапазону та унікальність значення.
void Parser::checkCaseLabel(SwitchContext& context, const ExprInfo& label) {
    if (!label.value) return;
    const Type& selector = context.selector;
    bool compatible = false;
    if (isIntegral(selector)) {
        compatible = isIntegral(label.type);
    } else if (selector.base == BaseType::String) {
        compatible = label.type.base == BaseType::String && !label.type.array;
    } else if (selector.base == BaseType::Enum) {
        compatible = label.type.base == BaseType::Enum && label.type.user == selector.user;
    }
    if (!compatible) {
        failSem(*label.token, std::format("case label {} of type {} does not match selector type {}",
                                          valueText(*label.value), typeName(label.type), typeName(selector)));
        return;
    }
    checkRange(selector, label, "case label");
    for (const Value& previous : context.labels) {
        if (previous == *label.value) {
            failSem(*label.token, std::format("duplicate case label {}", valueText(*label.value)));
        }
    }
    context.labels.push_back(*label.value);
}

}  // namespace minigroovy
