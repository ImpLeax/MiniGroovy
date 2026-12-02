// Трансляція ПОЛІЗ -> CIL. Кожен запис ПОЛІЗ перекладається у кілька
// інструкцій CIL (таблиця відповідності — у коментарях до translateRecord).
//
// CIL, як і PSM, — стекова машина, але її інструкції залежать від типу
// (stind.i4 чи stind.r8, ldelem.i4 чи ldelem.ref, рядкове == — виклик методу).
// Тому під час перекладу моделюється стек типів: для кожного запису ПОЛІЗ
// відомо, які значення знімаються зі стека і яке кладеться на нього.

#include "cil/cil.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace minigroovy {

namespace {

// ---------------------------------------------------------------------------
// Типи
// ---------------------------------------------------------------------------

bool isArrayType(const std::string& type) { return type.ends_with(']'); }

// Тип елемента масиву: int[5] -> int.
std::string elementType(const std::string& type) { return type.substr(0, type.find('[')); }

// Довжина масиву з оголошення: int[5] -> 5; параметр int[] -> 0.
int arrayLength(const std::string& type) {
    const auto open = type.find('[');
    const std::string digits = type.substr(open + 1, type.size() - open - 2);
    return digits.empty() ? 0 : std::stoi(digits);
}

// Масиви сумісні незалежно від довжини: int[5] передається як параметр int[].
std::string normalized(const std::string& type) {
    return isArrayType(type) ? elementType(type) + "[]" : type;
}

bool sameType(const std::string& a, const std::string& b) { return normalized(a) == normalized(b); }

// Тип CIL для типу PSM. float MiniGroovy — подвійної точності, тому float64.
std::string cilType(const std::string& type) {
    if (isArrayType(type)) return cilType(elementType(type)) + "[]";
    if (type == "int") return "int32";
    if (type == "float") return "float64";
    if (type == "bool") return "bool";
    if (type == "string") return "string";
    if (type == "void") return "void";
    throw CilError("unknown type '" + type + "'");
}

// Суфікс інструкцій stind/stelem для типу значення.
std::string storeSuffix(const std::string& type) {
    if (type == "int") return "i4";
    if (type == "float") return "r8";
    if (type == "bool") return "i1";
    return "ref";  // рядки й масиви — посилання
}

std::string loadElementSuffix(const std::string& type) {
    if (type == "int") return "i4";
    if (type == "float") return "r8";
    if (type == "bool") return "u1";
    return "ref";
}

// Імена в CIL беруться в апострофи: так допустимі x@1, switch@1 і слова,
// що збігаються з ключовими словами ilasm.
std::string quoted(const std::string& name) { return "'" + name + "'"; }

std::string methodName(const std::string& function) { return quoted("<Main>" + function); }

// Ім'я функції з імені модуля: base$factorial -> factorial.
std::string functionOf(const std::string& moduleName) { return moduleName.substr(moduleName.find('$') + 1); }

const std::string kException = "[mscorlib]System.Exception";

// ---------------------------------------------------------------------------
// Допоміжні методи середовища виконання MiniGroovy (пишуться в кожен .il).
// Вони відтворюють поведінку PSM там, де CLR поводиться інакше:
// формат виводу дійсних і логічних значень, ділення на нуль для float64,
// перевірка діапазону, тексти помилок, ліміт глибини викликів.
// ---------------------------------------------------------------------------

const char* const kRuntime = R"IL(
  // ---------------------------------------------------------------------
  // MiniGroovy runtime helpers
  // ---------------------------------------------------------------------

  .field private static int32 '<rt>depth'
  .field private static bool '<rt>midLine'
  .field private static class [mscorlib]System.IO.TextReader '<rt>input'

  // Every output goes through this method: it remembers whether the last
  // line is unfinished, so that an error message starts on a new line.
  .method private hidebysig static void '<rt>Out'(string 'text') cil managed
  {
    ldarg.0
    call void [mscorlib]System.Console::Write(string)
    ldarg.0
    callvirt instance int32 [mscorlib]System.String::get_Length()
    brfalse DONE
    ldarg.0
    ldstr "\n"
    callvirt instance bool [mscorlib]System.String::EndsWith(string)
    ldc.i4.0
    ceq
    stsfld bool Program::'<rt>midLine'
  DONE:
    ret
  }

  .method private hidebysig static void '<rt>WriteInt'(int32 'value') cil managed
  {
    ldarga.s 'value'
    call class [mscorlib]System.Globalization.CultureInfo [mscorlib]System.Globalization.CultureInfo::get_InvariantCulture()
    call instance string [mscorlib]System.Int32::ToString(class [mscorlib]System.IFormatProvider)
    call void Program::'<rt>Out'(string)
    ret
  }

  // 2.75 -> 2.75, 1 -> 1.0, 1E+20 -> 1e+20, NaN -> nan
  .method private hidebysig static void '<rt>WriteFloat'(float64 'value') cil managed
  {
    .locals init (string 'text')
    ldarg.0
    call bool [mscorlib]System.Double::IsNaN(float64)
    brfalse NOT_NAN
    ldstr "nan"
    br WRITE
  NOT_NAN:
    ldarg.0
    call bool [mscorlib]System.Double::IsPositiveInfinity(float64)
    brfalse NOT_INF
    ldstr "inf"
    br WRITE
  NOT_INF:
    ldarg.0
    call bool [mscorlib]System.Double::IsNegativeInfinity(float64)
    brfalse FINITE
    ldstr "-inf"
    br WRITE
  FINITE:
    ldarga.s 'value'
    ldstr "R"
    call class [mscorlib]System.Globalization.CultureInfo [mscorlib]System.Globalization.CultureInfo::get_InvariantCulture()
    call instance string [mscorlib]System.Double::ToString(string, class [mscorlib]System.IFormatProvider)
    ldstr "E"
    ldstr "e"
    callvirt instance string [mscorlib]System.String::Replace(string, string)
    stloc 'text'
    ldloc 'text'
    ldstr "."
    callvirt instance bool [mscorlib]System.String::Contains(string)
    brtrue DONE
    ldloc 'text'
    ldstr "e"
    callvirt instance bool [mscorlib]System.String::Contains(string)
    brtrue DONE
    ldloc 'text'
    ldstr ".0"
    call string [mscorlib]System.String::Concat(string, string)
    stloc 'text'
  DONE:
    ldloc 'text'
  WRITE:
    call void Program::'<rt>Out'(string)
    ret
  }

  .method private hidebysig static void '<rt>WriteBool'(bool 'value') cil managed
  {
    ldarg.0
    brtrue IS_TRUE
    ldstr "false"
    br WRITE
  IS_TRUE:
    ldstr "true"
  WRITE:
    call void Program::'<rt>Out'(string)
    ret
  }

  // read(): one line of input as UTF-8 (a byte order mark is skipped);
  // the end of input gives an empty string.
  .method private hidebysig static string '<rt>Read'() cil managed
  {
    ldsfld class [mscorlib]System.IO.TextReader Program::'<rt>input'
    brtrue READ
    call class [mscorlib]System.IO.Stream [mscorlib]System.Console::OpenStandardInput()
    newobj instance void [mscorlib]System.Text.UTF8Encoding::.ctor()
    newobj instance void [mscorlib]System.IO.StreamReader::.ctor(class [mscorlib]System.IO.Stream, class [mscorlib]System.Text.Encoding)
    stsfld class [mscorlib]System.IO.TextReader Program::'<rt>input'
  READ:
    ldsfld class [mscorlib]System.IO.TextReader Program::'<rt>input'
    callvirt instance string [mscorlib]System.IO.TextReader::ReadLine()
    dup
    brtrue DONE
    pop
    ldstr ""
  DONE:
    ret
  }

  // int(String)
  .method private hidebysig static int32 '<rt>ToInt'(string 'text') cil managed
  {
    .locals init (int32 'result')
    ldarg.0
    ldc.i4.7
    call class [mscorlib]System.Globalization.CultureInfo [mscorlib]System.Globalization.CultureInfo::get_InvariantCulture()
    ldloca 'result'
    call bool [mscorlib]System.Int32::TryParse(string, valuetype [mscorlib]System.Globalization.NumberStyles, class [mscorlib]System.IFormatProvider, int32&)
    brfalse FAIL
    ldloc 'result'
    ret
  FAIL:
    ldstr "cannot convert \"{0}\" to int"
    ldarg.0
    call string [mscorlib]System.String::Format(string, object)
    newobj instance void [mscorlib]System.FormatException::.ctor(string)
    throw
  }

  // float(String)
  .method private hidebysig static float64 '<rt>ToFloat'(string 'text') cil managed
  {
    .locals init (float64 'result')
    ldarg.0
    ldc.i4 167
    call class [mscorlib]System.Globalization.CultureInfo [mscorlib]System.Globalization.CultureInfo::get_InvariantCulture()
    ldloca 'result'
    call bool [mscorlib]System.Double::TryParse(string, valuetype [mscorlib]System.Globalization.NumberStyles, class [mscorlib]System.IFormatProvider, float64&)
    brfalse FAIL
    ldloc 'result'
    ret
  FAIL:
    ldstr "cannot convert \"{0}\" to float"
    ldarg.0
    call string [mscorlib]System.String::Format(string, object)
    newobj instance void [mscorlib]System.FormatException::.ctor(string)
    throw
  }

  // Division of float64 values: CLR would give Infinity, MiniGroovy reports an error.
  .method private hidebysig static float64 '<rt>Div'(float64 'a', float64 'b') cil managed
  {
    ldarg.1
    ldc.r8 0.0
    bne.un OK
    ldstr "division by zero"
    newobj instance void [mscorlib]System.DivideByZeroException::.ctor(string)
    throw
  OK:
    ldarg.0
    ldarg.1
    div
    ret
  }

  // Range type check: low..high chk_op
  .method private hidebysig static int32 '<rt>Check'(int32 'value', int32 'low', int32 'high') cil managed
  {
    ldarg.0
    ldarg.1
    blt FAIL
    ldarg.0
    ldarg.2
    bgt FAIL
    ldarg.0
    ret
  FAIL:
    ldstr "value {0} is out of range {1}..{2}"
    ldarg.0
    box [mscorlib]System.Int32
    ldarg.1
    box [mscorlib]System.Int32
    ldarg.2
    box [mscorlib]System.Int32
    call string [mscorlib]System.String::Format(string, object, object, object)
    newobj instance void [mscorlib]System.OverflowException::.ctor(string)
    throw
  }

  // String array elements start as "" (newarr gives null references).
  .method private hidebysig static string[] '<rt>NewStrings'(int32 'length') cil managed
  {
    .locals init (string[] 'items', int32 'i')
    ldarg.0
    newarr [mscorlib]System.String
    stloc 'items'
    br TEST
  LOOP:
    ldloc 'items'
    ldloc 'i'
    ldstr ""
    stelem.ref
    ldloc 'i'
    ldc.i4.1
    add
    stloc 'i'
  TEST:
    ldloc 'i'
    ldarg.0
    blt LOOP
    ldloc 'items'
    ret
  }

  // Call depth limit, as in PSM: a deep recursion is reported as a runtime
  // error instead of an uncatchable StackOverflowException.
  .method private hidebysig static void '<rt>Enter'() cil managed
  {
    ldsfld int32 Program::'<rt>depth'
    ldc.i4.1
    add
    dup
    stsfld int32 Program::'<rt>depth'
    ldc.i4 10000
    blt OK
    ldstr "call stack overflow"
    newobj instance void [mscorlib]System.Exception::.ctor(string)
    throw
  OK:
    ret
  }

  .method private hidebysig static void '<rt>Leave'() cil managed
  {
    ldsfld int32 Program::'<rt>depth'
    ldc.i4.1
    sub
    stsfld int32 Program::'<rt>depth'
    ret
  }

  // Runtime error: message and exit code 1, as in PSM.
  .method private hidebysig static void '<rt>Abort'(class [mscorlib]System.Exception 'exception') cil managed
  {
    ldsfld bool Program::'<rt>midLine'
    brfalse MESSAGE
    call void [mscorlib]System.Console::WriteLine()
  MESSAGE:
    ldstr "CLR: runtime error: "
    ldarg.0
    callvirt instance string [mscorlib]System.Exception::get_Message()
    call string [mscorlib]System.String::Concat(string, string)
    call void [mscorlib]System.Console::WriteLine(string)
    ldstr "CLR: execution aborted"
    call void [mscorlib]System.Console::WriteLine(string)
    ldc.i4.1
    call void [mscorlib]System.Environment::Exit(int32)
    ret
  }
)IL";

// ---------------------------------------------------------------------------
// Переклад одного модуля ПОЛІЗ в один метод CIL
// ---------------------------------------------------------------------------

// Рядок тіла методу: інструкція CIL, мітка або коментар із записом ПОЛІЗ.
struct Line {
    std::string text;
    std::string comment;  // записи ПОЛІЗ, з яких отримано інструкцію
    bool label = false;
};

// Де зберігається змінна: локальна змінна методу, параметр або статичне
// поле класу Program (глобальні змінні, доступні функціям).
struct Storage {
    enum class Kind { Local, Arg, Field };
    Kind kind = Kind::Local;
    std::string type;  // тип PSM
};

class MethodTranslator {
public:
    MethodTranslator(const PostfixProgram& program, const PostfixModule& module, const std::set<std::string>& fields,
                     bool isMain)
        : program_(program), module_(module), isMain_(isMain) {
        const PostfixModule& main = program.modules.front();
        if (isMain_) {
            for (const PostfixVar& var : module.vars) {
                const bool field = fields.contains(var.name);
                vars_[var.name] = {field ? Storage::Kind::Field : Storage::Kind::Local, var.type};
                if (!field) locals_.push_back(var);
            }
        } else {
            for (std::size_t i = 0; i < module.vars.size(); ++i) {
                const PostfixVar& var = module.vars[i];
                const bool param = static_cast<int>(i) < module.arity;
                vars_[var.name] = {param ? Storage::Kind::Arg : Storage::Kind::Local, var.type};
                (param ? params_ : locals_).push_back(var);
            }
            for (const std::string& name : module.globals) {
                for (const PostfixVar& var : main.vars) {
                    if (var.name == name) vars_[name] = {Storage::Kind::Field, var.type};
                }
            }
        }
    }

    // Перекласти код модуля; результат — рядки тіла методу (без заголовка).
    void translate() {
        if (!isMain_) emit("call void Program::'<rt>Enter'()");
        const auto& code = module_.code;
        for (index_ = 0; index_ < code.size(); ++index_) {
            comment_ += (comment_.empty() ? "" : "  ") + instructionText(code[index_]);
            translateRecord(code[index_]);
        }
        // Кінець методу не може бути досяжним: у Main далі йде leave, а функцію,
        // що повертає значення, семантичний аналіз перевіряє на return на всіх шляхах.
        if (!isMain_ && reachable_) {
            if (module_.returnType == "void") {
                emit("call void Program::'<rt>Leave'()");
                emit("ret");
            } else {
                emit("ldstr \"function ended without return\"");
                emit("newobj instance void " + kException + "::.ctor(string)");
                emit("throw");
            }
        }
    }

    // Повний текст методу за шаблоном.
    std::string text() const {
        std::ostringstream out;
        if (isMain_) {
            out << "  .method private hidebysig static void Main() cil managed\n  {\n    .entrypoint\n";
        } else {
            std::string params;
            for (const PostfixVar& p : params_) params += (params.empty() ? "" : ", ") + cilType(p.type) + " " + quoted(p.name);
            out << "  .method assembly hidebysig static " << cilType(module_.returnType) << "\n          "
                << methodName(functionOf(module_.name)) << "(" << params << ") cil managed\n  {\n";
        }
        out << "    .maxstack " << std::max(8, maxDepth_) << '\n';
        std::vector<PostfixVar> locals = locals_;
        for (const auto& [name, type] : temps_) locals.push_back({name, type});
        if (!locals.empty()) {
            out << "    .locals init (";
            for (std::size_t i = 0; i < locals.size(); ++i) {
                out << (i == 0 ? "" : ",\n                  ")
                    << std::format("[{}] {} {}", i, cilType(locals[i].type), quoted(locals[i].name));
            }
            out << ")\n";
        }

        const std::string indent = isMain_ ? "      " : "    ";
        if (isMain_) out << "    .try\n    {\n";
        for (const Line& line : lines_) {
            if (line.label) {
                out << indent.substr(2) << line.text << '\n';
                continue;
            }
            std::string row = indent + line.text;
            if (!line.comment.empty()) {
                if (line.text.empty()) {
                    row = indent + "// " + line.comment;
                } else {
                    row = std::format("{:<39} // {}", row, line.comment);
                }
            }
            out << row << '\n';
        }
        if (isMain_) {
            out << indent << "leave END\n"
                << "    }\n"
                << "    catch " << kException << "\n    {\n"
                << indent << "call void Program::'<rt>Abort'(class " << kException << ")\n"
                << indent << "leave END\n"
                << "    }\n"
                << "  END:\n"
                << "    ret\n";
        }
        out << "  } // end of method Program::" << (isMain_ ? "Main" : methodName(functionOf(module_.name))) << '\n';
        return out.str();
    }

private:
    const PostfixProgram& program_;
    const PostfixModule& module_;
    bool isMain_;
    std::map<std::string, Storage> vars_;
    std::vector<PostfixVar> params_;
    std::vector<PostfixVar> locals_;
    std::vector<std::pair<std::string, std::string>> temps_;  // тимчасові змінні для SWAP

    std::vector<Line> lines_;
    std::string comment_;
    std::size_t index_ = 0;

    // Модель стека: типи PSM значень, "&тип" — адреса змінної (l-val),
    // "label:m1" — мітка ПОЛІЗ (у CIL мітка стає операндом інструкції переходу).
    std::vector<std::string> stack_;
    int maxDepth_ = 0;
    bool reachable_ = true;
    std::map<std::string, std::vector<std::string>> labelStacks_;  // стан стека на мітках

    [[noreturn]] void fail(const std::string& message) const {
        const std::string record = index_ < module_.code.size() ? instructionText(module_.code[index_]) : "end";
        throw CilError(std::format("module {}, instruction {} ({}): {}", module_.name, index_, record, message));
    }

    void emit(const std::string& text) {
        lines_.push_back({text, comment_, false});
        comment_.clear();
    }

    void emitComment() {
        lines_.push_back({"", comment_, false});
        comment_.clear();
    }

    void push(const std::string& type) {
        stack_.push_back(type);
        const auto depth = std::count_if(stack_.begin(), stack_.end(),
                                         [](const std::string& t) { return !t.starts_with("label:"); });
        maxDepth_ = std::max(maxDepth_, static_cast<int>(depth));
    }

    std::string pop() {
        if (stack_.empty()) fail("the stack is empty");
        std::string top = stack_.back();
        stack_.pop_back();
        return top;
    }

    // Значення (не адреса й не мітка).
    std::string popValue() {
        std::string type = pop();
        if (type.starts_with('&') || type.starts_with("label:")) fail("a value is expected on the stack");
        return type;
    }

    std::string popLabel() {
        const std::string top = pop();
        if (!top.starts_with("label:")) fail("a label is expected on the stack");
        return top.substr(6);
    }

    std::string popAddress() {
        const std::string top = pop();
        if (!top.starts_with('&')) fail("an l-value is expected on the stack");
        return top.substr(1);
    }

    // Запам'ятати стан стека для мітки, на яку виконується перехід.
    void rememberStack(const std::string& label) {
        const auto [it, added] = labelStacks_.try_emplace(label, stack_);
        if (!added && it->second != stack_) fail("different stack states at label " + label);
    }

    const Storage& storage(const std::string& name) {
        const auto it = vars_.find(name);
        if (it == vars_.end()) fail("unknown variable '" + name + "'");
        return it->second;
    }

    std::string fieldRef(const Storage& s, const std::string& name) const {
        return cilType(s.type) + " Program::" + quoted(name);
    }

    // Тимчасова змінна заданого типу (slot розрізняє дві змінні одного типу).
    // Символу @ немає в ідентифікаторах MiniGroovy, тому імена не збігаються.
    std::string tempLocal(const std::string& type, int slot) {
        const std::string name = std::format("tmp@{}{}", cilType(type), slot == 1 ? "" : "_" + std::to_string(slot));
        const bool declared = std::any_of(temps_.begin(), temps_.end(), [&](const auto& t) { return t.first == name; });
        if (!declared) temps_.emplace_back(name, type);
        return quoted(name);
    }

    // -----------------------------------------------------------------------
    // Таблиця відповідності ПОЛІЗ -> CIL
    // -----------------------------------------------------------------------
    void translateRecord(const Instruction& r) {
        const std::string& lex = r.lexeme;
        const std::string& tok = r.token;

        if (tok == "label") {  // m1 label -> операнд наступної інструкції переходу
            push("label:" + lex);
        } else if (tok == "l-val") {  // x l-val -> адреса змінної
            const Storage& s = storage(lex);
            if (s.kind == Storage::Kind::Local) emit("ldloca " + quoted(lex));
            if (s.kind == Storage::Kind::Arg) emit("ldarga " + quoted(lex));
            if (s.kind == Storage::Kind::Field) emit("ldsflda " + fieldRef(s, lex));
            push("&" + s.type);
        } else if (tok == "r-val") {  // x r-val -> значення змінної
            const Storage& s = storage(lex);
            if (s.kind == Storage::Kind::Local) emit("ldloc " + quoted(lex));
            if (s.kind == Storage::Kind::Arg) emit("ldarg " + quoted(lex));
            if (s.kind == Storage::Kind::Field) emit("ldsfld " + fieldRef(s, lex));
            push(normalized(s.type));
        } else if (tok == "int") {
            emit("ldc.i4 " + lex);
            push("int");
        } else if (tok == "float") {
            emit("ldc.r8 " + lex);
            push("float");
        } else if (tok == "bool") {
            emit(lex == "true" ? "ldc.i4.1" : "ldc.i4.0");
            push("bool");
        } else if (tok == "string") {
            emit("ldstr " + lex);  // escape-послідовності \n \t \r \" \\ у ilasm ті самі
            push("string");
        } else if (tok == "assign_op") {  // = -> stind.<тип>
            const std::string value = popValue();
            const std::string target = popAddress();
            if (!sameType(value, target)) fail("cannot assign " + value + " to " + target);
            emit("stind." + storeSuffix(normalized(target)));
        } else if (tok == "math_op" || tok == "pow_op") {
            translateMath(lex);
        } else if (tok == "rel_op") {
            translateRelation(lex);
        } else if (tok == "bool_op") {
            translateBool(lex);
        } else if (tok == "jf") {  // m JF -> brfalse m
            const std::string label = popLabel();
            if (popValue() != "bool") fail("JF expects a bool value");
            rememberStack(label);
            emit("brfalse " + label);
        } else if (tok == "jump") {  // m JMP -> br m
            const std::string label = popLabel();
            rememberStack(label);
            emit("br " + label);
            reachable_ = false;
            stack_.clear();
        } else if (tok == "colon") {  // m : -> m:
            const std::string label = popLabel();
            if (reachable_) {
                rememberStack(label);
            } else {
                const auto it = labelStacks_.find(label);
                stack_ = it != labelStacks_.end() ? it->second : std::vector<std::string>{};
            }
            reachable_ = true;
            lines_.push_back({label + ":", "", true});
            comment_.clear();
        } else if (tok == "conv") {
            push(translateConversion(lex, popValue()));
        } else if (tok == "chk_op") {
            translateCheck(lex);
        } else if (tok == "stack_op") {
            translateStack(lex);
        } else if (tok == "out_op") {
            translateOutput(lex);
        } else if (tok == "inp_op") {  // INP -> рядок вводу
            emit("call string Program::'<rt>Read'()");
            push("string");
        } else if (tok == "arr_op") {
            translateArray(lex);
        } else if (tok == "CALL") {
            translateCall(lex);
        } else if (lex == "RET" && tok.empty()) {
            translateReturn();
        } else {
            fail("instruction is not supported by the CIL translator");
        }
    }

    // + - * для int — інструкції з контролем переповнення (.ovf): CLR сама
    // кидає OverflowException, тому перевірка межі int після них не потрібна.
    void translateMath(const std::string& op) {
        if (op == "NEG") {
            const std::string type = popValue();
            if (type == "int") {
                emit("ldc.i4.m1");
                emit("mul.ovf");  // -(-2147483648) — переповнення
            } else if (type == "float") {
                emit("neg");
            } else {
                fail("NEG expects a number");
            }
            push(type);
            return;
        }
        const std::string right = popValue();
        const std::string left = popValue();
        if (left != right || (left != "int" && left != "float")) fail("arithmetic operands must be two ints or two floats");
        if (left == "int") {
            if (op == "+") emit("add.ovf");
            else if (op == "-") emit("sub.ovf");
            else if (op == "*") emit("mul.ovf");
            else fail("int operator " + op + " is not generated for MiniGroovy");
        } else {
            if (op == "+") emit("add");
            else if (op == "-") emit("sub");
            else if (op == "*") emit("mul");
            else if (op == "/") emit("call float64 Program::'<rt>Div'(float64, float64)");
            else if (op == "^") emit("call float64 [mscorlib]System.Math::Pow(float64, float64)");
            else fail("unknown arithmetic operator " + op);
        }
        push(left);
    }

    // Порівняння дають bool (0 або 1). <= і >= — заперечення > і <; для float64
    // використовуються .un-варіанти, щоб порівняння з NaN давало false.
    void translateRelation(const std::string& op) {
        const std::string right = popValue();
        const std::string left = popValue();
        if (left != right) fail("comparison of " + left + " and " + right);
        const bool isFloat = left == "float";
        if (left == "string") {
            if (op == "==") emit("call bool [mscorlib]System.String::op_Equality(string, string)");
            else if (op == "!=") emit("call bool [mscorlib]System.String::op_Inequality(string, string)");
            else fail("strings can only be compared with == and !=");
        } else if (op == "<") {
            emit("clt");
        } else if (op == ">") {
            emit("cgt");
        } else if (op == "==") {
            emit("ceq");
        } else if (op == "!=") {
            emit("ceq");
            emitNot();
        } else if (op == "<=") {
            emit(isFloat ? "cgt.un" : "cgt");
            emitNot();
        } else if (op == ">=") {
            emit(isFloat ? "clt.un" : "clt");
            emitNot();
        } else {
            fail("unknown comparison " + op);
        }
        push("bool");
    }

    void emitNot() {
        emit("ldc.i4.0");
        emit("ceq");
    }

    void translateBool(const std::string& op) {
        if (op == "NOT") {
            if (popValue() != "bool") fail("NOT expects a bool value");
            emitNot();
        } else if (op == "AND" || op == "OR") {
            if (popValue() != "bool" || popValue() != "bool") fail(op + " expects bool values");
            emit(op == "AND" ? "and" : "or");
        } else {
            fail("unknown logical operator " + op);
        }
        push("bool");
    }

    std::string translateConversion(const std::string& op, const std::string& from) {
        const auto expect = [&](const std::string& type) {
            if (from != type) fail(op + " expects " + type + ", found " + from);
        };
        if (op == "i2f") {
            expect("int");
            emit("conv.r8");
            return "float";
        }
        if (op == "f2i") {
            expect("float");
            emit("conv.ovf.i4");  // відкидання дробової частини, поза межами int — OverflowException
            return "int";
        }
        if (op == "s2i") {
            expect("string");
            emit("call int32 Program::'<rt>ToInt'(string)");
            return "int";
        }
        if (op == "s2f") {
            expect("string");
            emit("call float64 Program::'<rt>ToFloat'(string)");
            return "float";
        }
        fail("conversion " + op + " is not generated for MiniGroovy");
    }

    // low..high chk_op. Межі int32 вже гарантує CLR (тип int32 та інструкції .ovf),
    // тому для них код не генерується; для діапазонних типів — виклик перевірки.
    void translateCheck(const std::string& range) {
        const auto dots = range.find("..", 1);
        if (dots == std::string::npos) fail("wrong range " + range);
        const long long low = std::stoll(range.substr(0, dots));
        const long long high = std::stoll(range.substr(dots + 2));
        if (stack_.empty() || stack_.back() != "int") fail("chk_op expects an int value");
        if (low == std::numeric_limits<std::int32_t>::min() && high == std::numeric_limits<std::int32_t>::max()) {
            comment_ += "  (int32 overflow is checked by CLR)";
            emitComment();
            return;
        }
        emit(std::format("ldc.i4 {}", low));
        emit(std::format("ldc.i4 {}", high));
        emit("call int32 Program::'<rt>Check'(int32, int32, int32)");
    }

    void translateStack(const std::string& op) {
        if (op == "DUP") {
            const std::string top = popValue();
            emit("dup");
            push(top);
            push(top);
        } else if (op == "POP") {
            popValue();
            emit("pop");
        } else if (op == "NOP") {
            emit("nop");
        } else if (op == "SWAP") {
            translateSwap();
        } else {
            fail("unknown stack operation " + op);
        }
    }

    // У CIL немає інструкції обміну двох верхніх значень. Частий випадок
    // SWAP i2f SWAP (перетворення лівого операнда) перекладається через одну
    // тимчасову змінну: верхнє значення зберігається, лівий операнд
    // перетворюється, верхнє значення повертається на стек.
    void translateSwap() {
        const auto& code = module_.code;
        const std::string top = popValue();
        const std::string second = popValue();
        const bool convertSecond = index_ + 2 < code.size() && code[index_ + 1].token == "conv" &&
                                   code[index_ + 2].lexeme == "SWAP" && code[index_ + 2].token == "stack_op";
        if (convertSecond) {
            const std::string temp = tempLocal(top, 1);
            comment_ += "  " + instructionText(code[index_ + 1]) + "  " + instructionText(code[index_ + 2]);
            emit("stloc " + temp);
            ++index_;
            const std::string converted = translateConversion(code[index_].lexeme, second);
            ++index_;
            emit("ldloc " + temp);
            push(converted);
            push(top);
            return;
        }
        const std::string a = tempLocal(top, 1);
        const std::string b = tempLocal(second, 2);
        emit("stloc " + a);
        emit("stloc " + b);
        emit("ldloc " + a);
        emit("ldloc " + b);
        push(top);
        push(second);
    }

    // WRITE — вивід без переведення рядка (print MiniGroovy), OUT — з переведенням.
    void translateOutput(const std::string& op) {
        if (op != "WRITE" && op != "OUT") fail("unknown output instruction " + op);
        const std::string type = popValue();
        if (type == "int") emit("call void Program::'<rt>WriteInt'(int32)");
        else if (type == "float") emit("call void Program::'<rt>WriteFloat'(float64)");
        else if (type == "bool") emit("call void Program::'<rt>WriteBool'(bool)");
        else if (type == "string") emit("call void Program::'<rt>Out'(string)");
        else fail("cannot print a value of type " + type);
        if (op == "OUT") {
            emit("ldstr \"\\n\"");
            emit("call void Program::'<rt>Out'(string)");
        }
    }

    // Масиви: ANEW -> newarr (рядки — порожні рядки замість null),
    // ALOAD -> ldelem.<тип>, ASTORE -> stelem.<тип>. Індекс перевіряє CLR.
    void translateArray(const std::string& op) {
        if (op == "ANEW") {
            const std::string type = popAddress();
            if (!isArrayType(type) || arrayLength(type) == 0) fail("ANEW expects an array of known length");
            const std::string element = elementType(type);
            emit(std::format("ldc.i4 {}", arrayLength(type)));
            if (element == "string") {
                emit("call string[] Program::'<rt>NewStrings'(int32)");
            } else {
                emit("newarr " + cilType(element));
            }
            emit("stind.ref");
        } else if (op == "ALOAD") {
            if (popValue() != "int") fail("array index must be int");
            const std::string array = popValue();
            if (!isArrayType(array)) fail("ALOAD expects an array");
            const std::string element = elementType(array);
            emit("ldelem." + loadElementSuffix(element));
            push(element);
        } else if (op == "ASTORE") {
            const std::string value = popValue();
            if (popValue() != "int") fail("array index must be int");
            const std::string array = popValue();
            if (!isArrayType(array) || elementType(array) != value) fail("ASTORE expects an array of " + value);
            emit("stelem." + storeSuffix(value));
        } else {
            fail("unknown array operation " + op);
        }
    }

    // f CALL -> call <тип> Program::'<Main>f'(<типи параметрів>).
    void translateCall(const std::string& function) {
        const PostfixModule* callee = nullptr;
        for (const PostfixModule& m : program_.modules) {
            if (m.name == program_.name + "$" + function) callee = &m;
        }
        if (callee == nullptr) fail("unknown function '" + function + "'");
        std::string params;
        for (int i = callee->arity - 1; i >= 0; --i) {
            const std::string& expected = callee->vars[static_cast<std::size_t>(i)].type;
            const std::string actual = popValue();
            if (!sameType(actual, expected)) fail(std::format("argument {} of '{}' must be {}", i + 1, function, expected));
        }
        for (int i = 0; i < callee->arity; ++i) {
            params += (i == 0 ? "" : ", ") + cilType(callee->vars[static_cast<std::size_t>(i)].type);
        }
        emit(std::format("call {} Program::{}({})", cilType(callee->returnType), methodName(function), params));
        if (callee->returnType != "void") push(normalized(callee->returnType));
    }

    // RET: у функції — повернення (результат лишається на стеку), у Main —
    // вихід із захищеного блоку .try.
    void translateReturn() {
        if (isMain_) {
            emit("leave END");
        } else {
            if (module_.returnType != "void") {
                const std::string value = popValue();
                if (!sameType(value, module_.returnType)) fail("function returns " + module_.returnType);
            }
            emit("call void Program::'<rt>Leave'()");
            emit("ret");
        }
        reachable_ = false;
        stack_.clear();
    }
};

}  // namespace

std::string translateToCil(const PostfixProgram& program) {
    if (program.modules.empty()) throw CilError("the program has no modules");

    // Глобальні змінні, якими користуються функції, стають статичними полями
    // класу Program; решта змінних головного модуля — локальні змінні Main.
    std::set<std::string> fields;
    for (const PostfixModule& module : program.modules) {
        for (const std::string& name : module.globals) fields.insert(name);
    }

    std::vector<std::string> methods;
    for (std::size_t i = 0; i < program.modules.size(); ++i) {
        MethodTranslator method(program, program.modules[i], fields, i == 0);
        method.translate();
        methods.push_back(method.text());
    }

    std::ostringstream out;
    out << "// Referenced Assemblies\n"
        << ".assembly extern mscorlib\n{\n"
        << "  .publickeytoken = (B7 7A 5C 56 19 34 E0 89 )\n"
        << "  .ver 4:0:0:0\n}\n\n"
        << "// Our assembly\n"
        << ".assembly " << quoted(program.name) << "\n{\n"
        << "  .hash algorithm 0x00008004\n"
        << "  .ver 0:0:0:0\n}\n\n"
        << ".module " << quoted(program.name + ".exe") << "\n\n"
        << ".class private auto ansi beforefieldinit Program\n"
        << "       extends [mscorlib]System.Object\n{\n";
    for (const PostfixVar& var : program.modules.front().vars) {
        if (fields.contains(var.name)) out << "  .field private static " << cilType(var.type) << ' ' << quoted(var.name) << '\n';
    }
    if (!fields.empty()) out << '\n';
    for (std::size_t i = 0; i < methods.size(); ++i) out << (i == 0 ? "" : "\n") << methods[i];
    out << kRuntime;
    out << "} // end of class Program\n";
    return out.str();
}

}  // namespace minigroovy
