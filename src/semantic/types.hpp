#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace minigroovy {

// Базові типи MiniGroovy та два види користувацьких типів.
enum class BaseType { Int, Float, Boolean, String, Void, Enum, Range };

// Користувацький тип: перелічення (enum) або діапазонний тип (type).
struct UserType {
    std::string name;
    BaseType kind = BaseType::Enum;  // Enum або Range
    std::vector<std::string> items;  // елементи перелічення
    std::int64_t low = 0;            // межі діапазонного типу
    std::int64_t high = 0;
};

// Тип значення, змінної або елемента масиву.
struct Type {
    BaseType base = BaseType::Void;
    const UserType* user = nullptr;  // для Enum і Range
    bool array = false;
    int length = 0;  // довжина масиву; 0 — параметр-масив, довжина якого невідома

    static Type of(BaseType base) { return Type{base}; }
};

// Значення перелічення: тип і номер елемента.
struct EnumItem {
    const UserType* type = nullptr;
    int index = 0;

    bool operator==(const EnumItem&) const = default;
};

// Значення, відоме під час трансляції (літерал або константа final).
// Рядок зберігається так, як записаний у тексті, разом із лапками.
using Value = std::variant<std::int64_t, double, bool, std::string, EnumItem>;

// Назва типу для повідомлень і таблиці імен: int, Percent, int[3], int[].
std::string typeName(const Type& type);

// Значення для повідомлень і таблиці імен: 5, 0.5, true, "text", State.ON.
std::string valueText(const Value& value);

// Числовий тип: int, float або діапазонний (масиви — ні).
bool isNumeric(const Type& type);

// Цілий тип: int або діапазонний.
bool isIntegral(const Type& type);

// Однаковий тип елементів (для передачі масиву в параметр-масив).
bool sameElementType(const Type& a, const Type& b);

// Тип результату бінарного оператора op або nullopt, якщо оператор
// не застосовний до таких операндів (type_error).
std::optional<Type> binaryResult(std::string_view op, const Type& left, const Type& right);

// Тип результату унарного оператора (- або !) або nullopt.
std::optional<Type> unaryResult(std::string_view op, const Type& operand);

// Чи можна записати значення типу from у місце типу to (присвоєння,
// ініціалізація, аргумент, return). Належність діапазону тут не перевіряється.
bool canAssign(const Type& to, const Type& from);

}  // namespace minigroovy
