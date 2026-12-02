// Генерування постфіксного коду (ПОЛІЗ) для віртуальної машини PSM.
// Методи викликаються з функцій розбору parseX() як семантичні процедури
// другого проходу; у першому проході (semantic_ == false) вони нічого не роблять.

#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <utility>

#include "parser/parser.hpp"

namespace minigroovy {

namespace {

// Межі типу int MiniGroovy (32 біти) для перевірки переповнення під час виконання.
const std::string kIntRange = std::format("{}..{}", std::numeric_limits<std::int32_t>::min(),
                                          std::numeric_limits<std::int32_t>::max());

bool isFloat(const Type& type) { return !type.array && type.base == BaseType::Float; }

// Тип PSM для типу MiniGroovy. Перелічення й діапазонні типи під час виконання — цілі числа.
std::string psmType(const Type& type) {
    std::string name;
    switch (type.base) {
        case BaseType::Int:
        case BaseType::Enum:
        case BaseType::Range: name = "int"; break;
        case BaseType::Float: name = "float"; break;
        case BaseType::Boolean: name = "bool"; break;
        case BaseType::String: name = "string"; break;
        case BaseType::Void: name = "void"; break;
    }
    if (type.array) name += type.length > 0 ? std::format("[{}]", type.length) : "[]";
    return name;
}

}  // namespace

// Запис ПОЛІЗ для значення, відомого під час трансляції (мітка case).
Instruction literalInstruction(const Value& value) {
    if (const auto* i = std::get_if<std::int64_t>(&value)) return {std::to_string(*i), "int"};
    if (const auto* d = std::get_if<double>(&value)) return {valueText(*d), "float"};
    if (const auto* b = std::get_if<bool>(&value)) return {*b ? "true" : "false", "bool"};
    if (const auto* s = std::get_if<std::string>(&value)) return {*s, "string"};  // разом із лапками
    return {std::to_string(std::get<EnumItem>(value).index), "int"};              // номер елемента enum
}

// ---------------------------------------------------------------------------
// Модулі
// ---------------------------------------------------------------------------

// Новий другий прохід: головний модуль порожній, код додається до нього.
void Parser::resetCodegen() {
    program_ = PostfixProgram{programName_, {}};
    program_.modules.push_back(PostfixModule{programName_, {}, {}, {}, {}, {}, "void", 0});
    main_ = ModuleState{&program_.modules.front(), 0, 0, {}};
    function_ = ModuleState{};
    gen_ = &main_;
}

// Кожна функція — окремий модуль ім'я_програми$ім'я_функції.
void Parser::beginFunctionModule(const FunctionInfo& function) {
    if (!semantic_) return;
    program_.modules.push_back(PostfixModule{programName_ + "$" + function.name, {}, {}, {}, {}, {},
                                            psmType(function.returnType), static_cast<int>(function.params.size())});
    function_ = ModuleState{&program_.modules.back(), 0, 0, {}};
    gen_ = &function_;
}

void Parser::endFunctionModule() {
    if (!semantic_) return;
    gen_ = &main_;
}

// Аналог postfixCodeGen(): додати запис до ПОЛІЗ поточного модуля.
void Parser::emit(std::string lexeme, std::string token) {
    if (!semantic_) return;
    gen_->module->code.push_back({std::move(lexeme), std::move(token)});
}

// ---------------------------------------------------------------------------
// Мітки
// ---------------------------------------------------------------------------

// Аналог createLabel(): нова мітка m1, m2, ... з поки що невідомим значенням.
std::string Parser::createLabel() {
    if (!semantic_) return {};
    std::string label = "m" + std::to_string(++gen_->labels);
    gen_->module->labels.emplace_back(label, -1);
    return label;
}

// Аналог setValLabel(): значення мітки — номер запису, під яким вона стоїть
// перед двокрапкою; далі до ПОЛІЗ додається «мітка :».
void Parser::setLabel(const std::string& label) {
    if (!semantic_) return;
    for (auto& [name, value] : gen_->module->labels) {
        if (name == label) value = static_cast<int>(gen_->module->code.size());
    }
    emit(label, "label");
    emit(":", "colon");
}

// Безумовний перехід: «мітка JMP».
void Parser::emitJump(const std::string& label) {
    emit(label, "label");
    emit("JMP", "jump");
}

// Умовний перехід: «мітка JF» — перехід, якщо на вершині стека false.
void Parser::emitJumpIfFalse(const std::string& label) {
    emit(label, "label");
    emit("JF", "jf");
}

// ---------------------------------------------------------------------------
// Змінні
// ---------------------------------------------------------------------------

// Ім'я змінної в модулі. Модуль має одну спільну область імен, тому ім'я,
// яке вже зайняте (затінення у вкладеному блоці або збіг із глобальною
// змінною, доступною функції), отримує суфікс @N. Символу @ немає в
// ідентифікаторах MiniGroovy, тож нове ім'я не збігається з іменами програми.
std::string Parser::reserveVariable(const std::string& name, const Type& type) {
    if (!semantic_) return {};
    const auto taken = [this](const std::string& candidate) {
        return gen_->names.contains(candidate) || (gen_ == &function_ && main_.names.contains(candidate));
    };
    std::string target = name;
    for (int suffix = 1; taken(target); ++suffix) target = std::format("{}@{}", name, suffix);
    gen_->names.insert(target);
    gen_->module->vars.push_back({target, psmType(type)});
    return target;
}

// Тимчасова змінна (селектор switch). Тип уточнюється після розбору виразу.
std::string Parser::reserveTemp(const std::string& prefix) {
    if (!semantic_) return {};
    std::string target;
    do {
        target = std::format("{}@{}", prefix, ++gen_->temps);
    } while (gen_->names.contains(target));
    gen_->names.insert(target);
    gen_->module->vars.push_back({target, "int"});
    return target;
}

void Parser::setVariableType(const std::string& name, const Type& type) {
    if (!semantic_) return;
    for (PostfixVar& var : gen_->module->vars) {
        if (var.name == name) var.type = psmType(type);
    }
}

// Звернення до змінної: «ім'я r-val» (значення) або «ім'я l-val» (місце запису).
// Глобальна змінна, використана у функції, додається до .globVarList модуля функції.
void Parser::emitVariable(const Symbol* symbol, const std::string& access) {
    if (!semantic_ || symbol == nullptr || symbol->target.empty()) return;
    if (gen_ == &function_ && symbol->level == 0) {
        auto& globals = gen_->module->globals;
        bool listed = false;
        for (const std::string& name : globals) listed = listed || name == symbol->target;
        if (!listed) globals.push_back(symbol->target);
    }
    emit(symbol->target, access);
}

// Значення за замовчуванням: PSM не дозволяє читати змінну до першого присвоєння,
// тому оголошення без ініціалізатора явно присвоює його.
void Parser::emitDefault(const Type& type) {
    switch (type.base) {
        case BaseType::Float: emit("0.0", "float"); break;
        case BaseType::Boolean: emit("false", "bool"); break;
        case BaseType::String: emit("\"\"", "string"); break;
        case BaseType::Range: emit(std::to_string(type.user != nullptr ? type.user->low : 0), "int"); break;
        default: emit("0", "int"); break;  // int та перший елемент перелічення
    }
}

// ---------------------------------------------------------------------------
// Перетворення типів і перевірки
// ---------------------------------------------------------------------------

// Перевірка, що ціле значення на вершині стека не вийшло за межі int (32 біти).
void Parser::emitIntCheck() { emit(kIntRange, "chk_op"); }

// Перед записом у змінну, елемент масиву, параметр або результат функції:
// неявне int -> float і перевірка належності діапазонному типу. Якщо значення
// відоме під час трансляції, діапазон уже перевірено семантичним аналізом.
void Parser::emitStore(const Type& to, const ExprInfo& from) {
    if (to.array) return;
    if (to.base == BaseType::Float && isIntegral(from.type)) {
        emit("i2f", "conv");
    } else if (to.base == BaseType::Range && to.user != nullptr) {
        const bool sameRange = from.type.base == BaseType::Range && from.type.user == to.user;
        if (!sameRange && !from.value) emit(std::format("{}..{}", to.user->low, to.user->high), "chk_op");
    }
}

// Інструкція з присвоєнням: значення вже на стеку над l-val (або над масивом та індексом).
void Parser::emitAssign(const TargetInfo& target, const ExprInfo& value) {
    emitStore(target.type, value);
    if (target.element) {
        emit("ASTORE", "arr_op");
    } else {
        emit("=", "assign_op");
    }
}

// Бінарний оператор після обох операндів. Операнди PSM мають бути одного типу,
// тому цілий операнд поруч із дійсним перетворюється i2f: правий — на вершині
// стека, лівий — під ним (SWAP i2f SWAP). Оператори / та ** завжди дійсні.
void Parser::emitBinary(const Token& op, const ExprInfo& left, const ExprInfo& right, const ExprInfo& result) {
    const std::string& o = op.lexeme;
    if (o == "&&" || o == "||") return;  // обчислюються за короткою схемою в parseAndExpr/parseOrExpr

    const bool numeric = isNumeric(left.type) && isNumeric(right.type);
    const bool toFloat = numeric && (o == "/" || o == "**" || isFloat(left.type) || isFloat(right.type));
    if (toFloat && isIntegral(left.type)) {
        emit("SWAP", "stack_op");
        emit("i2f", "conv");
        emit("SWAP", "stack_op");
    }
    if (toFloat && isIntegral(right.type)) emit("i2f", "conv");

    if (o == "**") {
        emit("^", "math_op");
    } else if (o == "+" || o == "-" || o == "*" || o == "/") {
        emit(o, "math_op");
        if (result.type.base == BaseType::Int) emitIntCheck();
    } else {
        emit(o, "rel_op");
    }
}

// Унарний мінус. Мінус перед числовим літералом згортається у від'ємний літерал
// (так записується -2147483648), інакше — NEG.
void Parser::emitNegate(const ExprInfo& operand, const ExprInfo& result) {
    if (!semantic_) return;
    auto& code = gen_->module->code;
    const bool numberLiteral =
        operand.literal && !code.empty() && (code.back().token == "int" || code.back().token == "float");
    const auto* value = result.value ? std::get_if<std::int64_t>(&*result.value) : nullptr;
    const bool fits = value == nullptr || (*value >= std::numeric_limits<std::int32_t>::min() &&
                                           *value <= std::numeric_limits<std::int32_t>::max());
    if (numberLiteral && fits) {
        std::string& lexeme = code.back().lexeme;
        lexeme = lexeme.starts_with('-') ? lexeme.substr(1) : "-" + lexeme;
        return;
    }
    emit("NEG", "math_op");
    if (result.type.base == BaseType::Int) emitIntCheck();
}

// Явне перетворення int(...) або float(...).
void Parser::emitConversion(const Type& to, const ExprInfo& argument) {
    const bool fromString = !argument.type.array && argument.type.base == BaseType::String;
    if (to.base == BaseType::Int) {
        if (isFloat(argument.type)) {
            emit("f2i", "conv");
            emitIntCheck();
        } else if (fromString) {
            emit("s2i", "conv");
            emitIntCheck();
        }
    } else if (isIntegral(argument.type)) {
        emit("i2f", "conv");
    } else if (fromString) {
        emit("s2f", "conv");
    }
}

// Виклик функції: «ім'я CALL»; прототип додається до .funcs модуля.
void Parser::emitCall(const FunctionInfo& function) {
    if (!semantic_) return;
    auto& funcs = gen_->module->funcs;
    bool listed = false;
    for (const PostfixFunction& f : funcs) listed = listed || f.name == function.name;
    if (!listed) {
        funcs.push_back({function.name, psmType(function.returnType), static_cast<int>(function.params.size())});
    }
    emit(function.name, "CALL");
}

}  // namespace minigroovy
