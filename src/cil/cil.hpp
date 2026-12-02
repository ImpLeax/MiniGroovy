#pragma once

// Трансляція програми з ПОЛІЗ у CIL (Common Intermediate Language) для
// віртуальної машини CLR (.NET). Результат — текст .il-файлу, з якого
// асемблер ilasm створює виконувану збірку .exe.

#include <stdexcept>
#include <string>

#include "postfix/postfix.hpp"

namespace minigroovy {

// Запис ПОЛІЗ, який не можна перекласти у CIL (невідома інструкція,
// неузгоджені типи на стеку).
class CilError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Перекласти всі модулі програми у CIL: головний модуль — метод Main,
// модуль кожної функції — статичний метод класу Program.
std::string translateToCil(const PostfixProgram& program);

}  // namespace minigroovy
