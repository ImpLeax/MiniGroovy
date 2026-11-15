#pragma once

// Спільні допоміжні функції тестів: трансляція тексту MiniGroovy у ПОЛІЗ
// і виконання отриманої програми власною PSM.

#include <string>

#include "postfix/postfix.hpp"

namespace minigroovy::test {

struct Compiled {
    bool ok = false;
    std::string error;  // перша лексична, синтаксична або семантична помилка
    PostfixProgram program;
};

struct Execution {
    bool ok = false;
    std::string output;  // вивід програми
    std::string error;   // повідомлення про помилку виконання
};

// Лексичний, синтаксичний і семантичний аналіз з генеруванням ПОЛІЗ.
Compiled compile(const std::string& source, const std::string& name = "test");

// Записати модулі у форматі .postfix (текст) і виконати їх у PSM з даним вводом.
Execution execute(const PostfixProgram& program, const std::string& input = "");

// Трансляція й виконання одним викликом.
Execution compileAndRun(const std::string& source, const std::string& input = "");

}  // namespace minigroovy::test
