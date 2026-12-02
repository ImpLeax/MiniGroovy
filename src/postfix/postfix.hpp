#pragma once

#include <cstddef>
#include <deque>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace minigroovy {

// Запис ПОЛІЗ: лексема та токен, наприклад ("+", "math_op") або ("x", "l-val").
// Інструкція RET не має токена.
struct Instruction {
    std::string lexeme;
    std::string token;

    bool operator==(const Instruction&) const = default;
};

// Змінна модуля з секції .vars: ім'я та тип PSM (int, float, bool, string, int[3], int[]).
struct PostfixVar {
    std::string name;
    std::string type;
};

// Прототип функції з секції .funcs: ім'я, тип результату та кількість параметрів.
struct PostfixFunction {
    std::string name;
    std::string type;
    int arity = 0;
};

// Модуль PSM: головна програма або одна функція (окремий файл .postfix).
struct PostfixModule {
    std::string name;                                  // base або base$factorial
    std::vector<PostfixVar> vars;                      // спершу параметри, далі локальні змінні
    std::vector<std::string> globals;                  // .globVarList
    std::vector<PostfixFunction> funcs;                // .funcs
    std::vector<std::pair<std::string, int>> labels;   // .labels: мітка -> номер запису ПОЛІЗ
    std::vector<Instruction> code;                     // .code
    // Сигнатура функції (у файл .postfix не записується, потрібна для трансляції у CIL):
    // тип результату й кількість параметрів; для головного модуля — void і 0.
    std::string returnType = "void";
    int arity = 0;

    std::string fileName() const { return name + ".postfix"; }
};

// Програма у ПОЛІЗ: перший модуль — головний, далі — модулі функцій.
// deque не переміщує елементи при додаванні, тому посилання на модулі стабільні.
struct PostfixProgram {
    std::string name;
    std::deque<PostfixModule> modules;
};

// Записати модуль у форматі .postfix (директиви .target, .version, секції .vars ... .code).
void writeModule(std::ostream& out, const PostfixModule& module);

// Текст однієї інструкції для таблиць: «x l-val», «RET».
std::string instructionText(const Instruction& instruction);

}  // namespace minigroovy
