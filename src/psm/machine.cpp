#include "psm/machine.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <fstream>
#include <limits>
#include <sstream>
#include <string_view>

namespace minigroovy::psm {

namespace {

// Токени інструкцій, які розпізнає машина: стандартні (як у PSM.py) і розширення arr_op, chk_op.
constexpr std::string_view kTokens[] = {"int",      "float",   "bool",   "string",  "l-val",    "r-val",
                                        "label",    "colon",   "assign_op", "math_op", "pow_op", "rel_op",
                                        "out_op",   "inp_op",  "conv",   "bool_op", "cat_op",   "stack_op",
                                        "jf",       "jump",    "CALL",   "arr_op",  "chk_op"};

std::string trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return std::string(text.substr(first, last - first + 1));
}

// Коментар // поза рядковим літералом.
std::string stripComment(const std::string& line) {
    bool inString = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (inString) {
            if (c == '\\') {
                ++i;
            } else if (c == '"') {
                inString = false;
            }
        } else if (c == '"') {
            inString = true;
        } else if (c == '/' && i + 1 < line.size() && line[i + 1] == '/') {
            return line.substr(0, i);
        }
    }
    return line;
}

// Розділити рядок за останнім пробільним символом: «ім'я тип», «лексема токен».
bool splitLast(const std::string& line, std::string& first, std::string& second) {
    const auto pos = line.find_last_of(" \t");
    if (pos == std::string::npos) return false;
    first = trim(std::string_view(line).substr(0, pos));
    second = trim(std::string_view(line).substr(pos + 1));
    return !first.empty() && !second.empty();
}

// Рядковий літерал у лапках; escape-послідовності \n \t \r \" \\ — розширення для MiniGroovy.
std::optional<std::string> decodeString(const std::string& lexeme) {
    if (lexeme.size() < 2 || lexeme.front() != '"' || lexeme.back() != '"') return std::nullopt;
    std::string result;
    for (std::size_t i = 1; i + 1 < lexeme.size(); ++i) {
        char c = lexeme[i];
        if (c == '\\' && i + 2 < lexeme.size()) {
            const char next = lexeme[++i];
            switch (next) {
                case 'n': c = '\n'; break;
                case 't': c = '\t'; break;
                case 'r': c = '\r'; break;
                default: c = next; break;  // \" і \\ .
            }
        }
        result += c;
    }
    return result;
}

template <typename T>
bool parseNumber(std::string_view text, T& value) {
    if (!text.empty() && text.front() == '+') text.remove_prefix(1);
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    return ec == std::errc{} && ptr == text.data() + text.size() && !text.empty();
}

// Рядок для протоколу: керівні символи показуються як escape-послідовності.
std::string escape(const std::string& text) {
    std::string result;
    for (const char c : text) {
        switch (c) {
            case '\n': result += "\\n"; break;
            case '\t': result += "\\t"; break;
            case '\r': result += "\\r"; break;
            case '"': result += "\\\""; break;
            case '\\': result += "\\\\"; break;
            default: result += c; break;
        }
    }
    return result;
}

// Значення за замовчуванням елемента масиву.
Value defaultValue(const std::string& type) {
    if (type == "float") return 0.0;
    if (type == "bool") return false;
    if (type == "string") return std::string{};
    return std::int64_t{0};
}

bool isArrayType(const std::string& type) { return type.ends_with(']'); }

// Тип елементів і довжина для типу масиву int[3] (довжина 0 — параметр int[]).
std::pair<std::string, std::size_t> arrayType(const std::string& type) {
    const auto open = type.find('[');
    std::size_t length = 0;
    parseNumber(std::string_view(type).substr(open + 1, type.size() - open - 2), length);
    return {type.substr(0, open), length};
}

// Дійсне число в записі, як у Python: 2.5, 4.0, 0.001, 1e+16.
std::string formatDouble(double value) {
    if (std::isnan(value)) return "nan";
    if (std::isinf(value)) return value < 0 ? "-inf" : "inf";
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::scientific);
    const std::string text(buffer, result.ptr);
    const auto e = text.find('e');
    const int exponent = std::stoi(text.substr(e + 1));
    if (exponent < -4 || exponent >= 16) return text;

    std::string mantissa = text.substr(0, e);
    const bool negative = mantissa.front() == '-';
    if (negative) mantissa.erase(0, 1);
    std::string digits;
    for (const char c : mantissa) {
        if (c != '.') digits += c;
    }
    const int point = exponent + 1;  // кількість цифр перед десятковою крапкою
    std::string fixed;
    if (point <= 0) {
        fixed = "0." + std::string(static_cast<std::size_t>(-point), '0') + digits;
    } else if (static_cast<std::size_t>(point) >= digits.size()) {
        fixed = digits + std::string(static_cast<std::size_t>(point) - digits.size(), '0') + ".0";
    } else {
        fixed = digits.substr(0, static_cast<std::size_t>(point)) + "." + digits.substr(static_cast<std::size_t>(point));
    }
    return (negative ? "-" : "") + fixed;
}

}  // namespace

std::string valueType(const Value& value) {
    switch (value.index()) {
        case 0: return "int";
        case 1: return "float";
        case 2: return "bool";
        case 3: return "string";
        default: return std::get<std::shared_ptr<Array>>(value)->elementType + "[]";
    }
}

std::string formatValue(const Value& value, bool groovyStyle) {
    if (const auto* i = std::get_if<std::int64_t>(&value)) return std::to_string(*i);
    if (const auto* d = std::get_if<double>(&value)) return formatDouble(*d);
    if (const auto* b = std::get_if<bool>(&value)) {
        if (groovyStyle) return *b ? "true" : "false";
        return *b ? "True" : "False";
    }
    if (const auto* s = std::get_if<std::string>(&value)) return *s;
    const Array& array = *std::get<std::shared_ptr<Array>>(value);
    std::string text = "[";
    for (std::size_t i = 0; i < array.items.size(); ++i) {
        if (i > 0) text += ", ";
        text += formatValue(array.items[i], groovyStyle);
    }
    return text + "]";
}

// ---------------------------------------------------------------------------
// Завантаження модулів
// ---------------------------------------------------------------------------

Module parseModule(const std::string& name, const std::string& text) {
    Module module;
    module.name = name;
    std::istringstream input(text);
    std::string raw;
    std::string section;
    int lineNumber = 0;
    bool hasCode = false;
    const auto error = [&](const std::string& message) {
        throw LoadError{std::format("{}.postfix, line {}: {}", name, lineNumber, message)};
    };

    while (std::getline(input, raw)) {
        ++lineNumber;
        const std::string line = trim(stripComment(raw));
        if (line.empty() || line == "(") continue;
        if (line == ")") {
            section.clear();
            continue;
        }
        if (line.front() == '.') {
            // Директива: .target: ..., .version: ..., .vars(, .code( ...
            const auto end = line.find_first_of("(:");
            section = trim(std::string_view(line).substr(1, end == std::string::npos ? std::string::npos : end - 1));
            if (section == "code") hasCode = true;
            if (section == "target" || section == "version") section.clear();
            continue;
        }

        std::string first;
        std::string second;
        if (section == "vars") {
            if (!splitLast(line, first, second)) error("wrong variable declaration: " + line);
            if (module.varTypes.contains(first)) error("duplicate variable: " + first);
            module.vars.emplace_back(first, second);
            module.varTypes[first] = second;
        } else if (section == "globVarList") {
            module.globals.push_back(line);
        } else if (section == "labels") {
            int value = 0;
            if (!splitLast(line, first, second) || !parseNumber(second, value) || value < 0) {
                error("wrong label declaration: " + line);
            }
            if (module.labels.contains(first)) error("duplicate label: " + first);
            module.labels[first] = value;
        } else if (section == "funcs") {
            // ім'я тип кількість_параметрів
            std::string rest;
            int arity = 0;
            if (!splitLast(line, rest, second) || !parseNumber(second, arity) || !splitLast(rest, first, rest)) {
                error("wrong function declaration: " + line);
            }
            if (rest != "void" && rest != "int" && rest != "float" && rest != "bool" && rest != "string") {
                error("wrong function type: " + line);
            }
            module.funcs[first] = {rest, arity};
        } else if (section == "code") {
            Instruction instruction;
            instruction.line = lineNumber;
            if (line == "RET") {
                instruction.lexeme = "RET";
            } else if (line.front() == '"') {
                // Рядковий літерал може містити пробіли.
                std::size_t close = 1;
                while (close < line.size() && line[close] != '"') close += line[close] == '\\' ? 2 : 1;
                if (close >= line.size()) error("unterminated string literal: " + line);
                instruction.lexeme = line.substr(0, close + 1);
                instruction.token = trim(std::string_view(line).substr(close + 1));
            } else if (!splitLast(line, instruction.lexeme, instruction.token)) {
                error("unsupported instruction: " + line);
            }
            const std::string& token = instruction.token;
            if (instruction.lexeme != "RET" &&
                std::find(std::begin(kTokens), std::end(kTokens), token) == std::end(kTokens)) {
                error("unsupported instruction: " + line);
            }
            // Літерали розбираються одразу під час завантаження.
            if (token == "int") {
                std::int64_t value = 0;
                if (!parseNumber(instruction.lexeme, value)) error("wrong int value: " + instruction.lexeme);
                instruction.literal = value;
            } else if (token == "float") {
                double value = 0;
                if (!parseNumber(instruction.lexeme, value)) error("wrong float value: " + instruction.lexeme);
                instruction.literal = value;
            } else if (token == "bool") {
                std::string lower = instruction.lexeme;
                std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return std::tolower(c); });
                if (lower != "true" && lower != "false") error("wrong bool value: " + instruction.lexeme);
                instruction.literal = lower == "true";
            } else if (token == "string") {
                const auto value = decodeString(instruction.lexeme);
                if (!value) error("string literal must be enclosed in double quotes: " + instruction.lexeme);
                instruction.literal = *value;
            }
            module.code.push_back(std::move(instruction));
        }
        // Невідомі секції (наприклад, .constants) пропускаються.
    }
    if (!hasCode) throw LoadError{std::format("{}.postfix: section .code is missing", name)};

    // Мітки, яких немає в .labels, визначаються за місцем «мітка :» у коді.
    for (std::size_t i = 0; i + 1 < module.code.size(); ++i) {
        if (module.code[i].token == "label" && module.code[i + 1].token == "colon") {
            module.labels.try_emplace(module.code[i].lexeme, static_cast<int>(i));
        }
    }
    return module;
}

std::optional<std::string> DirectorySource::read(const std::string& module) const {
    std::ifstream file(directory_ / (module + ".postfix"), std::ios::binary);
    if (!file) return std::nullopt;
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

std::optional<std::string> MemorySource::read(const std::string& module) const {
    const auto it = modules_.find(module);
    if (it == modules_.end()) return std::nullopt;
    return it->second;
}

// ---------------------------------------------------------------------------
// Виконавчий механізм
// ---------------------------------------------------------------------------

Machine::Machine(const ModuleSource& source, std::istream& in, std::ostream& out, std::ostream* debug)
    : source_(source), in_(in), out_(out), debug_(debug) {}

const Module& Machine::loadModule(const std::string& name) {
    if (const auto it = modules_.find(name); it != modules_.end()) return *it->second;
    const std::optional<std::string> text = source_.read(name);
    if (!text) throw LoadError{std::format("module file '{}.postfix' not found", name)};
    auto module = std::make_unique<Module>(parseModule(name, *text));
    if (debug_ != nullptr) {
        *debug_ << std::format("Module {}: {} instructions\n", name, module->code.size());
        for (std::size_t i = 0; i < module->code.size(); ++i) {
            const Instruction& ins = module->code[i];
            *debug_ << std::format("  {:>4}  {} {}\n", i, ins.lexeme, ins.token);
        }
        if (!module->labels.empty()) {
            std::vector<std::pair<int, std::string>> labels;
            for (const auto& [label, value] : module->labels) labels.emplace_back(value, label);
            std::sort(labels.begin(), labels.end());
            *debug_ << "  Labels:";
            for (const auto& [value, label] : labels) *debug_ << std::format(" {}={}", label, value);
            *debug_ << '\n';
        }
    }
    return *modules_.emplace(name, std::move(module)).first->second;
}

RunResult Machine::run(const std::string& mainModule) {
    try {
        root_ = mainModule;
        frames_.clear();
        pushFrame(loadModule(mainModule), {}, -1);
        if (debug_ != nullptr) *debug_ << "Execution:\n";
        while (!frames_.empty()) {
            Frame& current = frame();
            if (current.pc >= current.module->code.size()) {
                if (frames_.size() == 1) {
                    // Програма завершилася успішно, лише якщо стек даних порожній.
                    if (!current.stack.empty()) fail("operand stack is not empty at the end of the program");
                    frames_.pop_back();
                    break;
                }
                ret();  // кінець коду функції без RET
                continue;
            }
            step();
        }
        return {};
    } catch (const LoadError& error) {
        return {false, error.message};
    }
}

void Machine::pushFrame(const Module& module, const std::string& function, int enclosing) {
    Frame& f = frames_.emplace_back();
    f.module = &module;
    f.function = function;
    f.enclosing = enclosing;
    for (const auto& [name, type] : module.vars) f.vars[name];  // оголошені, але ще без значень
}

void Machine::step() {
    Frame& f = frame();
    const Instruction& ins = f.module->code[f.pc];
    const std::string& token = ins.token;
    const std::string& lexeme = ins.lexeme;
    bool advance = true;

    if (ins.literal) {
        push(*ins.literal);
    } else if (token == "l-val") {
        f.stack.push_back({StackItem::Kind::LValue, {}, lexeme});
    } else if (token == "r-val") {
        push(readVariable(lexeme));  // значення копіюється на стек одразу
    } else if (token == "label") {
        f.stack.push_back({StackItem::Kind::Label, {}, lexeme});
    } else if (token == "colon") {
        if (pop().kind != StackItem::Kind::Label) fail("colon expects a label");
    } else if (token == "assign_op") {
        Value value = popValue();
        const StackItem target = pop();
        if (target.kind != StackItem::Kind::LValue) fail("assignment target is not an l-value");
        store(resolve(frames_.size() - 1, target.name), target.name, std::move(value));
    } else if (token == "math_op" || token == "pow_op") {
        doMath(lexeme);
    } else if (token == "rel_op") {
        doRelation(lexeme);
    } else if (token == "bool_op") {
        doLogic(lexeme);
    } else if (token == "cat_op") {
        Value right = popValue();
        Value left = popValue();
        const auto* a = std::get_if<std::string>(&left);
        const auto* b = std::get_if<std::string>(&right);
        if (a == nullptr || b == nullptr) fail("CAT expects two strings");
        push(*a + *b);
    } else if (token == "conv") {
        doConversion(lexeme);
    } else if (token == "stack_op") {
        doStack(lexeme);
    } else if (token == "out_op") {
        doOutput(lexeme);
    } else if (token == "inp_op") {
        std::string line;
        if (!std::getline(in_, line)) line.clear();
        if (!line.empty() && line.back() == '\r') line.pop_back();
        // Консоль Windows може передати на початку вводу мітку порядку байтів UTF-8.
        if (firstInput_ && line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
        firstInput_ = false;
        push(line);
    } else if (token == "jf") {
        const StackItem label = pop();
        const Value condition = popValue();
        const auto* value = std::get_if<bool>(&condition);
        if (label.kind != StackItem::Kind::Label) fail("JF expects a label on top of the stack");
        if (value == nullptr) fail("JF expects a bool value, found " + valueType(condition));
        if (!*value) {
            jump(label.name);
            advance = false;
        }
    } else if (token == "jump") {
        const StackItem label = pop();
        if (label.kind != StackItem::Kind::Label) fail("JMP expects a label on top of the stack");
        jump(label.name);
        advance = false;
    } else if (token == "CALL") {
        call(lexeme);
        advance = false;
    } else if (lexeme == "RET") {
        ret();
        advance = false;
    } else if (token == "arr_op") {
        doArray(lexeme);
    } else if (token == "chk_op") {
        doCheck(lexeme);
    }
    if (advance) ++frame().pc;
    if (debug_ != nullptr && token != "CALL" && lexeme != "RET") trace(ins);
}

// Пошук змінної за правилом LEG: локальна область фрейму, глобальна (головний
// фрейм) для імен із .globVarList, далі — охоплюючі фрейми вкладених функцій.
Machine::Slot Machine::resolve(std::size_t frameIndex, const std::string& name) {
    Frame& f = frames_[frameIndex];
    if (const auto it = f.module->varTypes.find(name); it != f.module->varTypes.end()) {
        return {&f.vars[name], &it->second};
    }
    if (frameIndex > 0) {
        const auto& globals = f.module->globals;
        if (std::find(globals.begin(), globals.end(), name) != globals.end()) {
            Frame& main = frames_.front();
            if (const auto it = main.module->varTypes.find(name); it != main.module->varTypes.end()) {
                return {&main.vars[name], &it->second};
            }
        } else if (f.enclosing >= 0) {
            return resolve(static_cast<std::size_t>(f.enclosing), name);
        }
    }
    fail("unknown variable '" + name + "'");
}

Value Machine::readVariable(const std::string& name) {
    const Slot slot = resolve(frames_.size() - 1, name);
    if (!slot.value->has_value()) fail("use of uninitialized variable '" + name + "'");
    return **slot.value;
}

// Запис значення в змінну з перевіркою типу (PSM не перетворює типи неявно).
void Machine::store(Slot slot, const std::string& name, Value value) {
    const std::string& type = *slot.type;
    bool compatible = valueType(value) == type;
    if (isArrayType(type)) {
        const auto [element, length] = arrayType(type);
        const auto* array = std::get_if<std::shared_ptr<Array>>(&value);
        compatible = array != nullptr && (*array)->elementType == element &&
                     (length == 0 || (*array)->items.size() == length);
    }
    if (!compatible) {
        fail(std::format("type mismatch in assignment to '{}': {} expected, {} found", name, type, valueType(value)));
    }
    *slot.value = std::move(value);
}

Machine::StackItem Machine::pop() {
    auto& stack = frame().stack;
    if (stack.empty()) fail("not enough operands on the stack");
    StackItem item = std::move(stack.back());
    stack.pop_back();
    return item;
}

Value Machine::popValue() {
    StackItem item = pop();
    if (item.kind != StackItem::Kind::Value) fail("a value is expected, found '" + item.name + "'");
    return std::move(item.value);
}

void Machine::push(Value value) { frame().stack.push_back({StackItem::Kind::Value, std::move(value), {}}); }

void Machine::doMath(const std::string& op) {
    if (op == "NEG") {
        const Value value = popValue();
        if (const auto* i = std::get_if<std::int64_t>(&value)) {
            if (*i == std::numeric_limits<std::int64_t>::min()) fail("integer overflow");
            push(-*i);
        } else if (const auto* d = std::get_if<double>(&value)) {
            push(-*d);
        } else {
            fail("NEG can be applied only to numbers, found " + valueType(value));
        }
        return;
    }
    const Value right = popValue();
    const Value left = popValue();
    if (left.index() != right.index()) {
        fail(std::format("type mismatch in arithmetic operation: {} and {}", valueType(left), valueType(right)));
    }
    if (const auto* a = std::get_if<std::int64_t>(&left)) {
        const std::int64_t b = std::get<std::int64_t>(right);
        std::int64_t result = 0;
        bool overflow = false;
        if (op == "+") {
            overflow = __builtin_add_overflow(*a, b, &result);
        } else if (op == "-") {
            overflow = __builtin_sub_overflow(*a, b, &result);
        } else if (op == "*") {
            overflow = __builtin_mul_overflow(*a, b, &result);
        } else if (op == "/" || op == "%") {
            if (b == 0) fail("division by zero");
            overflow = *a == std::numeric_limits<std::int64_t>::min() && b == -1;
            if (!overflow) result = op == "/" ? *a / b : *a % b;
        } else if (op == "^") {
            if (b < 0) fail("negative exponent for an int power");
            result = 1;
            for (std::int64_t i = 0; i < b && !overflow; ++i) overflow = __builtin_mul_overflow(result, *a, &result);
        } else {
            fail("unknown arithmetic operator " + op);
        }
        if (overflow) fail("integer overflow");
        push(result);
    } else if (const auto* a = std::get_if<double>(&left)) {
        const double b = std::get<double>(right);
        if (op == "+") {
            push(*a + b);
        } else if (op == "-") {
            push(*a - b);
        } else if (op == "*") {
            push(*a * b);
        } else if (op == "/") {
            if (b == 0.0) fail("division by zero");
            push(*a / b);
        } else if (op == "%") {
            if (b == 0.0) fail("division by zero");
            push(std::fmod(*a, b));
        } else if (op == "^") {
            push(std::pow(*a, b));
        } else {
            fail("unknown arithmetic operator " + op);
        }
    } else {
        fail("arithmetic operation requires numbers, found " + valueType(left));
    }
}

// Порівняння. == і != для рядків — розширення для MiniGroovy.
void Machine::doRelation(const std::string& op) {
    const Value right = popValue();
    const Value left = popValue();
    if (left.index() != right.index()) {
        fail(std::format("type mismatch in relational operation: {} and {}", valueType(left), valueType(right)));
    }
    const bool isString = std::holds_alternative<std::string>(left);
    if (std::holds_alternative<std::shared_ptr<Array>>(left) || (isString && op != "==" && op != "!=")) {
        fail(std::format("operator {} cannot be applied to {}", op, valueType(left)));
    }
    const auto compare = [&](const auto& a, const auto& b) {
        if (op == "<") return a < b;
        if (op == "<=") return a <= b;
        if (op == ">") return a > b;
        if (op == ">=") return a >= b;
        if (op == "==") return a == b;
        if (op == "!=") return a != b;
        fail("unknown relational operator " + op);
    };
    bool result = false;
    switch (left.index()) {
        case 0: result = compare(std::get<0>(left), std::get<0>(right)); break;
        case 1: result = compare(std::get<1>(left), std::get<1>(right)); break;
        case 2: result = compare(std::get<2>(left), std::get<2>(right)); break;
        default: result = compare(std::get<3>(left), std::get<3>(right)); break;
    }
    push(result);
}

void Machine::doLogic(const std::string& op) {
    if (op == "NOT") {
        const Value value = popValue();
        const auto* b = std::get_if<bool>(&value);
        if (b == nullptr) fail("NOT can be applied only to bool, found " + valueType(value));
        push(!*b);
        return;
    }
    const Value right = popValue();
    const Value left = popValue();
    const auto* a = std::get_if<bool>(&left);
    const auto* b = std::get_if<bool>(&right);
    if (a == nullptr || b == nullptr) {
        fail(std::format("logical operation requires bool, found {} and {}", valueType(left), valueType(right)));
    }
    if (op == "AND") {
        push(*a && *b);
    } else if (op == "OR") {
        push(*a || *b);
    } else {
        fail("unknown logical operator " + op);
    }
}

void Machine::doConversion(const std::string& op) {
    const Value value = popValue();
    const std::string from = valueType(value);
    const auto expect = [&](const char* type) {
        if (from != type) fail(std::format("conversion {} cannot be applied to {}", op, from));
    };
    if (op == "i2f") {
        expect("int");
        push(static_cast<double>(std::get<std::int64_t>(value)));
    } else if (op == "f2i") {
        expect("float");
        const double d = std::trunc(std::get<double>(value));  // відкидання дробової частини
        if (!(d >= -9.2233720368547758e18 && d < 9.2233720368547758e18)) fail("cannot convert " + formatDouble(d) + " to int");
        push(static_cast<std::int64_t>(d));
    } else if (op == "i2s") {
        expect("int");
        push(std::to_string(std::get<std::int64_t>(value)));
    } else if (op == "f2s") {
        expect("float");
        push(formatDouble(std::get<double>(value)));
    } else if (op == "s2i") {
        expect("string");
        const std::string text = trim(std::get<std::string>(value));
        std::int64_t result = 0;
        if (!parseNumber(text, result)) fail("cannot convert \"" + std::get<std::string>(value) + "\" to int");
        push(result);
    } else if (op == "s2f") {
        expect("string");
        const std::string text = trim(std::get<std::string>(value));
        double result = 0;
        if (!parseNumber(text, result)) fail("cannot convert \"" + std::get<std::string>(value) + "\" to float");
        push(result);
    } else if (op == "b2i") {
        expect("bool");
        push(std::int64_t{std::get<bool>(value) ? 1 : 0});
    } else if (op == "i2b") {
        expect("int");
        push(std::get<std::int64_t>(value) != 0);
    } else {
        fail("unknown conversion " + op);
    }
}

void Machine::doStack(const std::string& op) {
    auto& stack = frame().stack;
    if (op == "POP") {
        pop();
    } else if (op == "DUP") {
        if (stack.empty()) fail("DUP on an empty stack");
        stack.push_back(stack.back());
    } else if (op == "SWAP") {
        if (stack.size() < 2) fail("SWAP needs two elements on the stack");
        std::swap(stack[stack.size() - 1], stack[stack.size() - 2]);
    } else if (op != "NOP") {
        fail("unknown stack operation " + op);
    }
}

// OUT друкує значення з нового рядка (як PSM.py), WRITE — без переведення рядка (розширення).
void Machine::doOutput(const std::string& op) {
    const Value value = popValue();
    if (op == "OUT") {
        write(formatValue(value, false) + "\n");
    } else if (op == "WRITE") {
        write(formatValue(value, true));
    } else {
        fail("unknown output instruction " + op);
    }
}

// Масиви (розширення): ANEW створює масив оголошеного типу, ALOAD читає елемент, ASTORE записує.
void Machine::doArray(const std::string& op) {
    if (op == "ANEW") {
        const StackItem target = pop();
        if (target.kind != StackItem::Kind::LValue) fail("ANEW expects an l-value");
        const Slot slot = resolve(frames_.size() - 1, target.name);
        const auto [element, length] = isArrayType(*slot.type) ? arrayType(*slot.type) : std::pair{std::string{}, std::size_t{0}};
        if (length == 0) fail(std::format("'{}' is not an array of known length", target.name));
        auto array = std::make_shared<Array>();
        array->elementType = element;
        array->items.assign(length, defaultValue(element));
        store(slot, target.name, std::move(array));
        return;
    }
    std::optional<Value> value;
    if (op == "ASTORE") value = popValue();
    const Value index = popValue();
    const Value arrayValue = popValue();
    const auto* i = std::get_if<std::int64_t>(&index);
    const auto* array = std::get_if<std::shared_ptr<Array>>(&arrayValue);
    if (array == nullptr) fail(op + " expects an array, found " + valueType(arrayValue));
    if (i == nullptr) fail("array index must be int, found " + valueType(index));
    auto& items = (*array)->items;
    if (*i < 0 || static_cast<std::size_t>(*i) >= items.size()) {
        fail(std::format("array index {} is out of bounds 0..{}", *i, items.size() - 1));
    }
    if (op == "ALOAD") {
        push(items[static_cast<std::size_t>(*i)]);
    } else if (op == "ASTORE") {
        if (valueType(*value) != (*array)->elementType) {
            fail(std::format("type mismatch in array element: {} expected, {} found", (*array)->elementType,
                             valueType(*value)));
        }
        items[static_cast<std::size_t>(*i)] = std::move(*value);
    } else {
        fail("unknown array operation " + op);
    }
}

// low..high chk_op (розширення): ціле на вершині стека має належати діапазону; стек не змінюється.
void Machine::doCheck(const std::string& range) {
    const auto dots = range.find("..", 1);
    std::int64_t low = 0;
    std::int64_t high = 0;
    if (dots == std::string::npos || !parseNumber(std::string_view(range).substr(0, dots), low) ||
        !parseNumber(std::string_view(range).substr(dots + 2), high)) {
        fail("wrong range " + range);
    }
    auto& stack = frame().stack;
    if (stack.empty() || stack.back().kind != StackItem::Kind::Value) fail("range check expects a value");
    const auto* value = std::get_if<std::int64_t>(&stack.back().value);
    if (value == nullptr) fail("range check expects int, found " + valueType(stack.back().value));
    if (*value < low || *value > high) fail(std::format("value {} is out of range {}", *value, range));
}

void Machine::jump(const std::string& label) {
    const auto& labels = frame().module->labels;
    const auto it = labels.find(label);
    if (it == labels.end()) fail("unknown label '" + label + "'");
    frame().pc = static_cast<std::size_t>(it->second);
}

// CALL: аргументи знімаються зі стека викликача й стають першими змінними нового фрейму.
void Machine::call(const std::string& function) {
    Frame& caller = frame();
    const auto declared = caller.module->funcs.find(function);
    if (declared == caller.module->funcs.end()) fail("unknown function '" + function + "'");
    if (frames_.size() >= kMaxFrames) fail("call stack overflow");
    const Module& callee = loadModule(root_ + "$" + function);
    const auto arity = static_cast<std::size_t>(declared->second.arity);
    if (caller.stack.size() < arity) fail(std::format("not enough arguments for function '{}'", function));
    if (callee.vars.size() < arity) fail(std::format("function '{}' declares fewer variables than parameters", function));

    std::vector<Value> args;
    for (std::size_t i = caller.stack.size() - arity; i < caller.stack.size(); ++i) {
        if (caller.stack[i].kind != StackItem::Kind::Value) fail("argument of '" + function + "' is not a value");
        args.push_back(caller.stack[i].value);
    }
    caller.stack.resize(caller.stack.size() - arity);

    // Вкладена функція (ім'я f1$f2 у модулі f1) бачить змінні охоплюючої функції.
    int enclosing = -1;
    const auto dollar = caller.module->name.find('$');
    if (dollar != std::string::npos && function.starts_with(caller.module->name.substr(dollar + 1) + "$")) {
        enclosing = static_cast<int>(frames_.size() - 1);
    }
    ++caller.pc;
    pushFrame(callee, function, enclosing);
    if (debug_ != nullptr) {
        std::string text;
        for (const Value& arg : args) text += std::format(" ({} {})", formatValue(arg, true), valueType(arg));
        *debug_ << std::format("{}--> CALL {}{}\n", std::string(frames_.size() * 2 - 4, ' '), function, text);
    }
    Frame& f = frame();
    for (std::size_t i = 0; i < arity; ++i) {
        const auto& [name, type] = callee.vars[i];
        store({&f.vars[name], &type}, name, std::move(args[i]));
    }
}

// RET: значення з вершини стека функції переходить на стек викликача (для void — нічого).
void Machine::ret() {
    if (frames_.size() == 1) fail("RET outside of a function");
    Frame& callee = frame();
    const Frame& caller = frames_[frames_.size() - 2];
    const FunctionDecl& declared = caller.module->funcs.at(callee.function);
    std::optional<Value> result;
    if (declared.type != "void") {
        if (callee.stack.empty()) fail(std::format("function '{}' ended without a return value", callee.function));
        Value value = popValue();
        if (valueType(value) != declared.type) {
            fail(std::format("type mismatch in return from '{}': {} expected, {} found", callee.function,
                             declared.type, valueType(value)));
        }
        result = std::move(value);
    }
    const std::string function = callee.function;
    frames_.pop_back();
    if (result) push(*result);
    if (debug_ != nullptr) {
        const std::string value = result ? std::format(" ({} {})", formatValue(*result, true), valueType(*result)) : "";
        *debug_ << std::format("{}<-- RET {}{}\n", std::string(frames_.size() * 2, ' '), function, value);
    }
}

void Machine::write(const std::string& text) {
    out_ << text;
    if (!text.empty()) atLineStart_ = text.back() == '\n';
}

void Machine::fail(const std::string& message) const {
    if (frames_.empty()) throw LoadError{message};
    const Frame& f = frames_.back();
    const std::size_t pc = std::min(f.pc, f.module->code.empty() ? 0 : f.module->code.size() - 1);
    const int line = f.module->code.empty() ? 0 : f.module->code[pc].line;
    throw LoadError{std::format("{} (module {}, instruction {}, line {})", message, f.module->name, pc, line)};
}

// Налагоджувальний протокол: номер виконаної інструкції та стек даних після неї.
void Machine::trace(const Instruction& ins) {
    if (debug_ == &out_ && !atLineStart_) {
        *debug_ << '\n';
        atLineStart_ = true;
    }
    const Frame& f = frame();
    std::string stack;
    for (const StackItem& item : f.stack) {
        if (item.kind == StackItem::Kind::Value) {
            const std::string text = formatValue(item.value, true);
            stack += std::format(" ({} {})", std::holds_alternative<std::string>(item.value) ? "\"" + escape(text) + "\"" : text,
                                 valueType(item.value));
        } else {
            stack += std::format(" ({} {})", item.name, item.kind == StackItem::Kind::LValue ? "l-val" : "label");
        }
    }
    const std::size_t executed = &ins - f.module->code.data();
    const bool sameFrame = executed < f.module->code.size();
    *debug_ << std::format("{}{:>4}  {:<24} stack:{}\n", std::string(frames_.size() * 2 - 2, ' '),
                           sameFrame ? std::to_string(executed) : "", ins.lexeme + " " + ins.token,
                           stack.empty() ? " []" : stack);
}

}  // namespace minigroovy::psm
