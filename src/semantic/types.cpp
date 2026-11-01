#include "semantic/types.hpp"

#include <format>

namespace minigroovy {

namespace {

std::string baseName(const Type& type) {
    switch (type.base) {
        case BaseType::Int: return "int";
        case BaseType::Float: return "float";
        case BaseType::Boolean: return "boolean";
        case BaseType::String: return "String";
        case BaseType::Void: return "void";
        case BaseType::Enum:
        case BaseType::Range: return type.user != nullptr ? type.user->name : "?";
    }
    return "?";
}

bool isScalar(const Type& type) { return !type.array && type.base != BaseType::Void; }

bool isBoolean(const Type& type) { return isScalar(type) && type.base == BaseType::Boolean; }

}  // namespace

std::string typeName(const Type& type) {
    if (!type.array) return baseName(type);
    return type.length > 0 ? std::format("{}[{}]", baseName(type), type.length) : baseName(type) + "[]";
}

std::string valueText(const Value& value) {
    if (const auto* i = std::get_if<std::int64_t>(&value)) return std::to_string(*i);
    if (const auto* d = std::get_if<double>(&value)) {
        std::string text = std::format("{}", *d);
        if (text.find_first_of(".en") == std::string::npos) text += ".0";
        return text;
    }
    if (const auto* b = std::get_if<bool>(&value)) return *b ? "true" : "false";
    if (const auto* s = std::get_if<std::string>(&value)) return *s;
    const EnumItem& item = std::get<EnumItem>(value);
    return item.type->name + "." + item.type->items[static_cast<std::size_t>(item.index)];
}

bool isNumeric(const Type& type) {
    return isScalar(type) &&
           (type.base == BaseType::Int || type.base == BaseType::Float || type.base == BaseType::Range);
}

bool isIntegral(const Type& type) {
    return isScalar(type) && (type.base == BaseType::Int || type.base == BaseType::Range);
}

bool sameElementType(const Type& a, const Type& b) { return a.base == b.base && a.user == b.user; }

// Правила типів операторів із розділу «Вирази» специфікації.
std::optional<Type> binaryResult(std::string_view op, const Type& left, const Type& right) {
    const bool numeric = isNumeric(left) && isNumeric(right);
    const bool integral = isIntegral(left) && isIntegral(right);

    if (op == "+" || op == "-" || op == "*") {
        // Діапазонний тип в арифметиці — це int; якщо є float, результат float.
        if (numeric) return Type::of(integral ? BaseType::Int : BaseType::Float);
    } else if (op == "/" || op == "**") {
        if (numeric) return Type::of(BaseType::Float);
    } else if (op == "<" || op == "<=" || op == ">" || op == ">=") {
        if (numeric) return Type::of(BaseType::Boolean);
    } else if (op == "==" || op == "!=") {
        const bool sameScalar = isScalar(left) && isScalar(right) && left.base == right.base;
        const bool comparable = numeric ||
                                (sameScalar && (left.base == BaseType::Boolean || left.base == BaseType::String)) ||
                                (sameScalar && left.base == BaseType::Enum && left.user == right.user);
        if (comparable) return Type::of(BaseType::Boolean);
    } else if (op == "&&" || op == "||") {
        if (isBoolean(left) && isBoolean(right)) return Type::of(BaseType::Boolean);
    }
    return std::nullopt;
}

std::optional<Type> unaryResult(std::string_view op, const Type& operand) {
    if (op == "-" && isNumeric(operand)) {
        return Type::of(operand.base == BaseType::Float ? BaseType::Float : BaseType::Int);
    }
    if (op == "!" && isBoolean(operand)) return Type::of(BaseType::Boolean);
    return std::nullopt;
}

bool canAssign(const Type& to, const Type& from) {
    if (!isScalar(to) || !isScalar(from)) return false;
    switch (to.base) {
        case BaseType::Float: return isNumeric(from);  // неявне перетворення int -> float
        case BaseType::Int:
        case BaseType::Range: return isIntegral(from);  // діапазон — підтип int
        case BaseType::Enum: return from.base == BaseType::Enum && from.user == to.user;
        default: return from.base == to.base;
    }
}

}  // namespace minigroovy
