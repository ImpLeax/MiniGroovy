#pragma once

#include <cstdint>
#include <deque>
#include <filesystem>
#include <istream>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

namespace minigroovy::psm {

// Віртуальна постфіксна машина (PSM) за специфікацією PSM: модулі .postfix,
// стек викликів із фреймів, у кожного фрейму — свої змінні та стек даних.
// Формат файлів сумісний з еталонною реалізацією PSM.py. Розширення для
// MiniGroovy: WRITE out_op, escape-послідовності в рядках, == і != для рядків,
// масиви (ANEW, ALOAD, ASTORE з токеном arr_op) та перевірка діапазону low..high chk_op.

struct Array;

// Значення PSM: int, float, bool, string або посилання на масив (розширення).
using Value = std::variant<std::int64_t, double, bool, std::string, std::shared_ptr<Array>>;

struct Array {
    std::string elementType;  // int, float, bool або string
    std::vector<Value> items;
};

// Інструкція модуля після завантаження. Літерали розібрано заздалегідь.
struct Instruction {
    std::string lexeme;
    std::string token;
    int line = 0;               // рядок у файлі .postfix
    std::optional<Value> literal;
};

struct FunctionDecl {
    std::string type;  // void, int, float, bool, string
    int arity = 0;
};

// Завантажений модуль: вміст одного файлу .postfix.
struct Module {
    std::string name;
    std::vector<std::pair<std::string, std::string>> vars;  // ім'я, тип — у порядку оголошення
    std::unordered_map<std::string, std::string> varTypes;
    std::vector<std::string> globals;
    std::unordered_map<std::string, FunctionDecl> funcs;
    std::unordered_map<std::string, int> labels;
    std::vector<Instruction> code;
};

// Помилка формату модуля або помилка виконання.
struct LoadError {
    std::string message;
};

// Розібрати текст модуля .postfix.
Module parseModule(const std::string& name, const std::string& text);

// Джерело тексту модулів: каталог із файлами .postfix або пам'ять (для тестів).
class ModuleSource {
public:
    virtual ~ModuleSource() = default;
    virtual std::optional<std::string> read(const std::string& module) const = 0;
};

class DirectorySource : public ModuleSource {
public:
    explicit DirectorySource(std::filesystem::path directory) : directory_(std::move(directory)) {}
    std::optional<std::string> read(const std::string& module) const override;

private:
    std::filesystem::path directory_;
};

class MemorySource : public ModuleSource {
public:
    void add(const std::string& module, std::string text) { modules_[module] = std::move(text); }
    std::optional<std::string> read(const std::string& module) const override;

private:
    std::map<std::string, std::string> modules_;
};

// Результат виконання програми.
struct RunResult {
    bool ok = true;
    std::string error;  // повідомлення про помилку виконання або завантаження
};

class Machine {
public:
    // in, out — консоль програми; debug — потік налагоджувального протоколу (nullptr — без нього).
    Machine(const ModuleSource& source, std::istream& in, std::ostream& out, std::ostream* debug = nullptr);

    // Завантажити головний модуль і виконати програму.
    RunResult run(const std::string& mainModule);

    // Чи закінчується вже виведений текст переведенням рядка (для друку повідомлення про помилку).
    bool atLineStart() const { return atLineStart_; }

    static constexpr std::size_t kMaxFrames = 10000;  // глибина стека викликів

private:
    // Елемент стека даних: значення, посилання на змінну (l-val) або мітка.
    struct StackItem {
        enum class Kind { Value, LValue, Label } kind = Kind::Value;
        Value value;
        std::string name;  // ім'я змінної або мітки
    };

    // Фрейм виклику: модуль, значення змінних, власний стек даних і лічильник команд.
    struct Frame {
        const Module* module = nullptr;
        std::unordered_map<std::string, std::optional<Value>> vars;
        std::vector<StackItem> stack;
        std::size_t pc = 0;
        std::string function;  // ім'я функції у .funcs викликача (порожнє для головного фрейму)
        int enclosing = -1;    // номер фрейму охоплюючої функції або -1
    };

    struct Slot {
        std::optional<Value>* value;
        const std::string* type;
    };

    const Module& loadModule(const std::string& name);
    void pushFrame(const Module& module, const std::string& function, int enclosing);
    void step();
    Slot resolve(std::size_t frameIndex, const std::string& name);
    Value readVariable(const std::string& name);
    StackItem pop();
    Value popValue();
    void push(Value value);
    void store(Slot slot, const std::string& name, Value value);

    void doMath(const std::string& op);
    void doRelation(const std::string& op);
    void doLogic(const std::string& op);
    void doConversion(const std::string& op);
    void doStack(const std::string& op);
    void doOutput(const std::string& op);
    void doArray(const std::string& op);
    void doCheck(const std::string& range);
    void jump(const std::string& label);
    void call(const std::string& function);
    void ret();

    void write(const std::string& text);
    [[noreturn]] void fail(const std::string& message) const;
    void trace(const Instruction& instruction);

    Frame& frame() { return frames_.back(); }

    const ModuleSource& source_;
    std::istream& in_;
    std::ostream& out_;
    std::ostream* debug_;
    std::map<std::string, std::unique_ptr<Module>> modules_;
    std::deque<Frame> frames_;  // стек викликів; deque зберігає посилання на фрейми стабільними
    std::string root_;          // ім'я головного модуля
    bool atLineStart_ = true;
    bool firstInput_ = true;  // перший рядок вводу ще не прочитано
};

// Текст значення: як у PSM.py для OUT (True/False) або як у MiniGroovy для WRITE (true/false).
std::string formatValue(const Value& value, bool groovyStyle);

// Тип значення в термінах PSM: int, float, bool, string, int[] ...
std::string valueType(const Value& value);

}  // namespace minigroovy::psm
