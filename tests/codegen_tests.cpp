// Модульні тести генерування ПОЛІЗ: точний постфіксний код для коротких
// фрагментів і результат виконання згенерованих програм у PSM.

#include "codegen_tests.hpp"

#include <format>
#include <string>
#include <vector>

#include "pipeline.hpp"

namespace minigroovy::test {

namespace {

std::string join(const std::vector<Instruction>& code) {
    std::string text;
    for (const Instruction& instruction : code) text += (text.empty() ? "" : " | ") + instructionText(instruction);
    return text;
}

// Код головного модуля має збігатися з очікуваною послідовністю записів.
void expectCode(TestRunner& t, const std::string& name, const std::string& source,
                const std::vector<std::string>& expected) {
    const Compiled compiled = compile(source);
    std::vector<Instruction> code;
    if (compiled.ok) code = compiled.program.modules.front().code;
    std::string expectedText;
    for (const std::string& item : expected) expectedText += (expectedText.empty() ? "" : " | ") + item;
    const std::string actual = compiled.ok ? join(code) : compiled.error;
    t.check(compiled.ok && actual == expectedText, name, std::format("expected {}\n       got      {}", expectedText, actual));
}

// Програма має виконатися без помилок і вивести output.
void expectOutput(TestRunner& t, const std::string& name, const std::string& source, const std::string& output,
                  const std::string& input = "") {
    const Execution run = compileAndRun(source, input);
    t.check(run.ok && run.output == output, name,
            std::format("expected output \"{}\", got \"{}\" {}", output, run.output, run.error));
}

// Виконання має завершитися аварійно з повідомленням, що містить fragment.
void expectRuntimeError(TestRunner& t, const std::string& name, const std::string& source,
                        const std::string& fragment) {
    const Execution run = compileAndRun(source);
    t.check(!run.ok && run.error.find(fragment) != std::string::npos, name,
            std::format("expected runtime error with \"{}\", got {}", fragment, run.ok ? "success" : run.error));
}

void testExactCode(TestRunner& t) {
    expectCode(t, "codegen: declaration with default value", "int a;", {"a l-val", "0 int", "= assign_op"});
    expectCode(t, "codegen: negative literal is folded", "int n = -5;", {"n l-val", "-5 int", "= assign_op"});
    expectCode(t, "codegen: int arithmetic is checked for overflow", "int a = 1; a = a + 2 * a;",
               {"a l-val", "1 int", "= assign_op", "a l-val", "a r-val", "2 int", "a r-val", "* math_op",
                "-2147483648..2147483647 chk_op", "+ math_op", "-2147483648..2147483647 chk_op", "= assign_op"});
    expectCode(t, "codegen: left int operand is converted under the right one", "int a = 2; float x = a * 1.5;",
               {"a l-val", "2 int", "= assign_op", "x l-val", "a r-val", "1.5 float", "SWAP stack_op", "i2f conv",
                "SWAP stack_op", "* math_op", "= assign_op"});
    expectCode(t, "codegen: division always gives float", "float x = 7 / 2;",
               {"x l-val", "7 int", "2 int", "SWAP stack_op", "i2f conv", "SWAP stack_op", "i2f conv", "/ math_op",
                "= assign_op"});
    expectCode(t, "codegen: power is right associative", "float x = 2 ** 3 ** 2;",
               {"x l-val", "2 int", "3 int", "2 int", "SWAP stack_op", "i2f conv", "SWAP stack_op", "i2f conv",
                "^ math_op", "SWAP stack_op", "i2f conv", "SWAP stack_op", "^ math_op", "= assign_op"});
    expectCode(t, "codegen: && uses short-circuit evaluation", "boolean b = true && false;",
               {"b l-val", "true bool", "DUP stack_op", "m1 label", "JF jf", "POP stack_op", "false bool",
                "m1 label", ": colon", "= assign_op"});
    expectCode(t, "codegen: if without else", "int x = 1; if (x > 0) { x = 2; }",
               {"x l-val", "1 int", "= assign_op", "x r-val", "0 int", "> rel_op", "m1 label", "JF jf", "x l-val",
                "2 int", "= assign_op", "m1 label", ": colon"});
    expectCode(t, "codegen: while loop", "int i = 0; while (i < 3) { i = i + 1; }",
               {"i l-val", "0 int", "= assign_op", "m1 label", ": colon", "i r-val", "3 int", "< rel_op",
                "m2 label", "JF jf", "i l-val", "i r-val", "1 int", "+ math_op", "-2147483648..2147483647 chk_op",
                "= assign_op", "m1 label", "JMP jump", "m2 label", ": colon"});
    expectCode(t, "codegen: range type check before assignment",
               "type P = 0..10; P p; int v = 4; p = v;",
               {"p l-val", "0 int", "= assign_op", "v l-val", "4 int", "= assign_op", "p l-val", "v r-val",
                "0..10 chk_op", "= assign_op"});
    expectCode(t, "codegen: array element store and load", "int a[2]; a[1] = a[0];",
               {"a l-val", "ANEW arr_op", "a r-val", "1 int", "a r-val", "0 int", "ALOAD arr_op", "ASTORE arr_op"});
    expectCode(t, "codegen: shadowed variable is renamed", "int x = 1; { int x = 2; print(x); }",
               {"x l-val", "1 int", "= assign_op", "x@1 l-val", "2 int", "= assign_op", "x@1 r-val",
                "WRITE out_op"});

    // Значення мітки — номер запису «мітка» перед двокрапкою.
    const Compiled compiled = compile("int x = 1; if (x > 0) { x = 2; } else { x = 3; }");
    bool labelsOk = compiled.ok;
    if (compiled.ok) {
        const PostfixModule& module = compiled.program.modules.front();
        for (const auto& [label, value] : module.labels) {
            const auto index = static_cast<std::size_t>(value);
            labelsOk = labelsOk && index + 1 < module.code.size() && module.code[index].lexeme == label &&
                       module.code[index + 1].token == "colon";
        }
    }
    t.check(labelsOk, "codegen: label values point to 'label :' pairs");

    // Функція — окремий модуль; глобальні змінні — у .globVarList.
    const Compiled functions = compile("int g = 1; int twice(int n) { return n * g * 2; } print(twice(3));");
    bool modulesOk = functions.ok && functions.program.modules.size() == 2;
    if (modulesOk) {
        const PostfixModule& f = functions.program.modules[1];
        modulesOk = f.name == "test$twice" && f.vars.size() == 1 && f.vars[0].name == "n" &&
                    f.globals == std::vector<std::string>{"g"} && f.code.back().lexeme == "RET" &&
                    functions.program.modules[0].funcs.size() == 1 &&
                    functions.program.modules[0].funcs[0].name == "twice";
    }
    t.check(modulesOk, "codegen: function module, parameters and global variables");
}

void testExecution(TestRunner& t) {
    expectOutput(t, "run: arithmetic and conversions",
                 "print(7 / 2); print(\" \"); print(2 ** 10); print(\" \"); print(int(3.9)); print(\" \");"
                 "print(int(-3.9)); print(\" \"); print(float(\"2.5\") + 1);",
                 "3.5 1024.0 3 -3 3.5");
    expectOutput(t, "run: boolean output and negation", "boolean b = !(1 > 2); print(b); print(!b);", "truefalse");
    expectOutput(t, "run: || skips the right operand", "int z = 0; print(z == 0 || 10 / z > 1);", "true");
    expectOutput(t, "run: && skips the right operand", "int z = 0; print(z != 0 && 10 / z > 1);", "false");
    expectOutput(t, "run: if and else", "int x = 5; if (x > 3) { print(\"big\"); } else { print(\"small\"); }", "big");
    expectOutput(t, "run: for loop with break",
                 "for (int i = 0; i < 10; i = i + 1) { if (i == 4) { break; } print(i); }", "0123");
    expectOutput(t, "run: nested while loops",
                 "int i = 0; while (i < 3) { int j = 0; while (j < i) { print(j); j = j + 1; } i = i + 1; }", "001");
    expectOutput(t, "run: switch with fallthrough and default in the middle",
                 "void f(int v) { switch (v) { case 1: print(\"a\"); default: print(\"d\"); case 2: print(\"b\"); "
                 "break; case 3: print(\"c\"); } } f(1); f(2); f(3); f(9);",
                 "adbbcdb");
    expectOutput(t, "run: switch on strings and enums",
                 "enum E { A, B } E e = E.B; switch (e) { case E.A: print(1); break; case E.B: print(2); }"
                 "String s = \"x\"; switch (s) { case \"y\": print(3); break; case \"x\": print(4); }",
                 "24");
    expectOutput(t, "run: recursion", "int fact(int n) { if (n <= 1) { return 1; } return n * fact(n - 1); } print(fact(10));",
                 "3628800");
    expectOutput(t, "run: mutual recursion and forward call",
                 "print(isEven(7)); boolean isEven(int n) { if (n == 0) { return true; } return isOdd(n - 1); }"
                 "boolean isOdd(int n) { if (n == 0) { return false; } return isEven(n - 1); }",
                 "false");
    expectOutput(t, "run: array is passed by reference",
                 "void fill(int a[], int v) { for (int i = 0; i < 3; i = i + 1) { a[i] = v + i; } }"
                 "int data[3]; fill(data, 5); print(data[0] + data[1] + data[2]);",
                 "18");
    expectOutput(t, "run: global variable changed by a function",
                 "int counter = 0; void inc() { counter = counter + 1; } inc(); inc(); print(counter);", "2");
    expectOutput(t, "run: parameter is passed by value", "void f(int n) { n = 5; } int x = 1; f(x); print(x);", "1");
    expectOutput(t, "run: result of a call statement is discarded", "int f() { return 1; } f(); print(\"ok\");", "ok");
    expectOutput(t, "run: shadowing in a block", "int x = 1; { int x = 2; print(x); } print(x);", "21");
    expectOutput(t, "run: local variable gets the default value in each iteration",
                 "for (int i = 0; i < 2; i = i + 1) { int s; s = s + i; print(s); }", "01");
    expectOutput(t, "run: read and string comparison", "String s = read(); if (s == \"abc\") { print(\"yes\"); }",
                 "yes", "abc\n");
    expectOutput(t, "run: int parsed from input", "int n = int(read()); print(n * 2);", "84", "42\n");
    expectOutput(t, "run: byte order mark at the start of the input is ignored", "print(int(read()) + 1);", "43",
                 "\xEF\xBB\xBF" "42\n");
    expectOutput(t, "run: escape sequences", "print(\"a\\tb\\n\\\"c\\\\\");", "a\tb\n\"c\\");
    expectOutput(t, "run: smallest int", "int m = -2147483648; print(m);", "-2147483648");
    expectOutput(t, "run: float argument converted from int", "float half(float x) { return x / 2; } print(half(3));",
                 "1.5");

    expectRuntimeError(t, "run: range type check", "type P = 0..10; P p; int v = 11; p = v;", "out of range 0..10");
    expectRuntimeError(t, "run: range check of an argument", "type P = 0..10; void f(P p) { } int v = 11; f(v);",
                       "out of range 0..10");
    expectRuntimeError(t, "run: range check of a return value", "type P = 0..10; P f(int v) { return v; } print(f(20));",
                       "out of range 0..10");
    expectRuntimeError(t, "run: int overflow", "int a = 2147483647; a = a + 1;", "out of range -2147483648..2147483647");
    expectRuntimeError(t, "run: negation overflow", "int a = -2147483647 - 1; a = -a;",
                       "out of range -2147483648..2147483647");
    expectRuntimeError(t, "run: index out of bounds", "int a[2]; int i = 2; a[i] = 1;", "out of bounds 0..1");
    expectRuntimeError(t, "run: negative index", "int a[2]; int i = -1; print(a[i]);", "out of bounds");
    expectRuntimeError(t, "run: division by zero", "int z = 0; print(1 / z);", "division by zero");
    expectRuntimeError(t, "run: wrong number format", "print(int(\"x1\"));", "cannot convert");
    expectRuntimeError(t, "run: call stack overflow", "void f() { f(); } f();", "call stack overflow");
}

}  // namespace

void runCodegenTests(TestRunner& t) {
    testExactCode(t);
    testExecution(t);
}

}  // namespace minigroovy::test
