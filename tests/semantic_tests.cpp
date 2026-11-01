// Модульні тести семантичного аналізу на коротких фрагментах коду.

#include "semantic_tests.hpp"

#include <format>
#include <string>

#include "lexer/lexer.hpp"
#include "parser/parser.hpp"
#include "semantic/types.hpp"

namespace minigroovy::test {

namespace {

struct Outcome {
    bool lexOk = false;
    ParseResult parse;
};

Outcome analyze(const std::string& source) {
    const LexResult lexed = Lexer(source).run();
    if (!lexed.ok()) return {};
    return {true, Parser(lexed.tokens).run()};
}

std::string describe(const Outcome& outcome) {
    if (!outcome.lexOk) return "lexical error";
    if (outcome.parse.error) {
        return std::format("syntax error at {}: {}", outcome.parse.error->line, outcome.parse.error->message);
    }
    if (outcome.parse.semanticError) {
        const SemanticError& e = *outcome.parse.semanticError;
        return std::format("semantic error at {}:{}: {}", e.line, e.column, e.message);
    }
    return "analyzed successfully";
}

// Фрагмент має бути синтаксично й семантично коректним.
void expectValid(TestRunner& t, const std::string& name, const std::string& source) {
    const Outcome outcome = analyze(source);
    t.check(outcome.lexOk && outcome.parse.ok(), name, describe(outcome));
}

// Семантичний аналіз має завершитися аварійно в рядку line з повідомленням, що містить fragment.
void expectSemanticError(TestRunner& t, const std::string& name, const std::string& source, int line,
                         const std::string& fragment) {
    const Outcome outcome = analyze(source);
    const auto& error = outcome.parse.semanticError;
    const bool ok = outcome.lexOk && !outcome.parse.error && error && error->line == line &&
                    error->message.find(fragment) != std::string::npos;
    t.check(ok, name, std::format("expected error at line {} with \"{}\", got {}", line, fragment, describe(outcome)));
}

void testTypeRules(TestRunner& t) {
    const Type i = Type::of(BaseType::Int);
    const Type f = Type::of(BaseType::Float);
    const Type b = Type::of(BaseType::Boolean);
    const Type s = Type::of(BaseType::String);
    const UserType percent{"Percent", BaseType::Range, {}, 0, 100};
    const Type p{BaseType::Range, &percent};

    t.check(binaryResult("+", i, i)->base == BaseType::Int, "int + int is int");
    t.check(binaryResult("+", i, f)->base == BaseType::Float, "int + float is float");
    t.check(binaryResult("/", i, i)->base == BaseType::Float, "int / int is float");
    t.check(binaryResult("**", i, i)->base == BaseType::Float, "int ** int is float");
    t.check(binaryResult("*", p, p)->base == BaseType::Int, "range * range is int");
    t.check(binaryResult("<", p, f)->base == BaseType::Boolean, "range < float is boolean");
    t.check(binaryResult("==", s, s)->base == BaseType::Boolean, "String == String is boolean");
    t.check(!binaryResult("+", s, s), "String + String is a type error");
    t.check(!binaryResult("<", b, b), "boolean < boolean is a type error");
    t.check(!binaryResult("&&", i, b), "int && boolean is a type error");
    t.check(!binaryResult("==", i, b), "int == boolean is a type error");
    t.check(unaryResult("-", p)->base == BaseType::Int, "-range is int");
    t.check(!unaryResult("!", i), "!int is a type error");

    t.check(canAssign(f, i), "int can be assigned to float");
    t.check(!canAssign(i, f), "float cannot be assigned to int");
    t.check(canAssign(p, i) && canAssign(i, p), "int and range are assignable both ways");
    t.check(!canAssign(s, i), "int cannot be assigned to String");
}

void testValidPrograms(TestRunner& t) {
    expectValid(t, "declarations with defaults and initializers",
                "int a; float b = 1; boolean c = true; String s = \"x\"; final float R = 2;");
    expectValid(t, "shadowing in a nested block", "int a = 1; { float a = 2.5; print(a); } print(a);");
    expectValid(t, "for variable is local to the loop",
                "for (int i = 0; i < 3; i = i + 1) { print(i); } int i = 5;");
    expectValid(t, "switch sections are separate scopes",
                "int n = 1; switch (n) { case 1: int x = 1; break; case 2: int x = 2; }");
    expectValid(t, "call before declaration and mutual recursion",
                "print(isEven(4));\n"
                "boolean isEven(int n) { if (n == 0) { return true; } return isOdd(n - 1); }\n"
                "boolean isOdd(int n) { if (n == 0) { return false; } return isEven(n - 1); }");
    expectValid(t, "range types and enum values",
                "enum E { A, B } type P = -5..5; final int M = 3; type Q = 0..M;\n"
                "P p = -5; Q q = M; int sum = p + q; E e = E.B; boolean same = e == E.A;");
    expectValid(t, "arrays and array parameters",
                "final int N = 2; int a[N] = {1, 2};\n"
                "void inc(int x[], int n) { for (int i = 0; i < n; i = i + 1) { x[i] = x[i] + 1; } }\n"
                "inc(a, N);");
    expectValid(t, "conversions and read", "int a = int(read()); float b = float(\"2.5\") + int(3.9);");
    expectValid(t, "switch returns on every path",
                "int f(int x) { switch (x) { case 0: return 1; default: return 2; } }");
    expectValid(t, "if-else returns on every path", "int f(int x) { if (x > 0) { return 1; } else { return 2; } }");
    expectValid(t, "break inside a loop inside switch does not cancel the switch return",
                "int f(int x) { switch (x) { default: while (true) { break; } return 1; } }");
    expectValid(t, "smallest int via unary minus", "int m = -2147483648;");
    expectValid(t, "case labels: negative int, string, final constant",
                "final String K = \"k\"; String s = read(); switch (s) { case \"a\": case K: print(1); }\n"
                "final int L = -1; int n = 0; switch (n) { case -2: case L: print(2); }");
}

void testNameErrors(TestRunner& t) {
    expectSemanticError(t, "undeclared variable", "int a = 1;\nprint(b);", 2, "'b' is not declared");
    expectSemanticError(t, "variable in its own initializer", "int a = a + 1;", 1, "'a' is not declared");
    expectSemanticError(t, "redeclaration in one scope", "int a;\nfloat a;", 2, "already declared");
    expectSemanticError(t, "parameter and local variable share a scope", "void f(int a) {\nint a = 1;\n}", 2,
                        "already declared");
    expectSemanticError(t, "duplicate parameters", "void f(int a, int a) { }", 1, "already declared");
    expectSemanticError(t, "local variable after its block", "{ int a = 1; }\nprint(a);", 2, "not declared");
    expectSemanticError(t, "global declared after the function", "void f() {\nprint(g);\n}\nint g = 1;", 2,
                        "'g' is not declared");
    expectSemanticError(t, "unknown type", "Color c;", 1, "type 'Color' is not declared");
    expectSemanticError(t, "variable used as a type", "int x;\nx y;", 2, "'x' is not a type");
    expectSemanticError(t, "undeclared function", "print(f(1));", 1, "function 'f' is not declared");
    expectSemanticError(t, "variable called as a function", "int f;\nf();", 2, "'f' is not a function");
    expectSemanticError(t, "duplicate function", "void f() { }\nvoid f() { }", 2, "already declared");
    expectSemanticError(t, "function name as a value", "int f() { return 1; }\nint x = f;", 2,
                        "used without a call");
    expectSemanticError(t, "duplicate enum item", "enum E { A, B, A }", 1, "duplicate enum item 'A'");
    expectSemanticError(t, "unknown enum item", "enum E { A }\nE e = E.B;", 2, "has no item 'B'");
}

void testDeclarationErrors(TestRunner& t) {
    expectSemanticError(t, "array size is not a known constant", "int n = 3;\nint a[n];", 2,
                        "must be a final int constant");
    expectSemanticError(t, "zero array size", "int a[0];", 1, "positive");
    expectSemanticError(t, "too few initializers", "int a[3] = {1, 2};", 1, "3 elements but 2 initializers");
    expectSemanticError(t, "initializer of a wrong type", "int a[2] = {1, true};", 1,
                        "element 1 of array 'a': cannot convert boolean to int");
    expectSemanticError(t, "empty range", "type P = 10..1;", 1, "greater than upper bound");
    expectSemanticError(t, "range bound is a variable", "int low = 0;\ntype P = low..9;", 2,
                        "must be a final int constant");
    expectSemanticError(t, "constant with a wrong type", "final int K = 1.5;", 1, "cannot convert float to int");
    expectSemanticError(t, "int literal out of range", "int big = 2147483648;", 1, "out of range for int");
}

void testExpressionErrors(TestRunner& t) {
    expectSemanticError(t, "arithmetic on boolean", "boolean b = true;\nint x = b + 1;", 2,
                        "operator '+' cannot be applied to boolean and int");
    expectSemanticError(t, "logical operator on int", "boolean b = 1 && true;", 1, "operator '&&'");
    expectSemanticError(t, "unary minus on String", "int x = -\"a\";", 1, "operator '-' cannot be applied to String");
    expectSemanticError(t, "not on int", "boolean b = !1;", 1, "operator '!'");
    expectSemanticError(t, "ordering of strings", "boolean b = \"a\" < \"b\";", 1, "operator '<'");
    expectSemanticError(t, "comparison of arrays", "int a[2];\nint b[2];\nboolean s = a == b;", 3,
                        "operator '=='");
    expectSemanticError(t, "float index", "int a[2];\nprint(a[1.0]);", 2, "array index must be int");
    expectSemanticError(t, "indexing a scalar", "int a;\nprint(a[0]);", 2, "'a' is not an array");
    expectSemanticError(t, "division by literal zero", "float x = 5 / 0;", 1, "division by zero");
    expectSemanticError(t, "division by float zero", "float x = 5.0 / 0.0;", 1, "division by zero");
    expectSemanticError(t, "conversion of boolean", "int x = int(true);", 1, "cannot convert boolean to int");
    expectSemanticError(t, "read result is a String", "int x = read();", 1, "cannot convert String to int");
    expectSemanticError(t, "void function in an expression", "void f() { }\nint x = f() + 1;", 2,
                        "void function 'f' cannot be used");
}

void testStatementErrors(TestRunner& t) {
    expectSemanticError(t, "assignment to a constant", "final int K = 1;\nK = 2;", 2, "cannot assign to constant");
    expectSemanticError(t, "array assigned as a whole", "int a[2];\nint b[2];\na = b;", 3, "as a whole");
    expectSemanticError(t, "assignment of float to int", "int a;\na = 2.5;", 2, "cannot convert float to int");
    expectSemanticError(t, "enum to another enum", "enum A { X }\nenum B { X }\nA a = B.X;", 3,
                        "cannot convert B to A");
    expectSemanticError(t, "range value out of bounds", "type P = 0..100;\nP p;\np = -1;", 3,
                        "value -1 is out of range 0..100");
    expectSemanticError(t, "range out of bounds in an argument", "type P = 0..9;\nvoid f(P p) { }\nf(10);", 3,
                        "argument 1 of 'f': value 10 is out of range");
    expectSemanticError(t, "non-boolean if condition", "int a = 1;\nif (a) { }", 2, "condition of 'if'");
    expectSemanticError(t, "non-boolean for condition", "for (int i = 0; i; i = i + 1) { }", 1,
                        "condition of 'for'");
    expectSemanticError(t, "print of an enum value", "enum E { A }\nprint(E.A);", 2, "print cannot output");
    expectSemanticError(t, "print of an array", "int a[2];\nprint(a);", 2, "print cannot output");
    expectSemanticError(t, "break outside of a loop", "void f() {\nbreak;\n}", 2, "break outside");
    expectSemanticError(t, "return outside of a function", "return;", 1, "return outside of a function");
    expectSemanticError(t, "return value from void", "void f() {\nreturn 1;\n}", 2, "cannot return a value");
    expectSemanticError(t, "return without value", "int f() {\nreturn;\n}", 2, "must return a value of type int");
    expectSemanticError(t, "wrong return type", "int f() {\nreturn \"x\";\n}", 2, "return value of 'f'");
    expectSemanticError(t, "missing return after a loop", "int f() {\nwhile (true) { return 1; }\n}", 1,
                        "does not return a value on every path");
    expectSemanticError(t, "switch with break does not return", "int f(int x) {\nswitch (x) { default: break; }\n}",
                        1, "does not return");
}

void testCallAndSwitchErrors(TestRunner& t) {
    expectSemanticError(t, "too many arguments", "void f(int a) { }\nf(1, 2);", 2, "expects 1 argument(s) but 2");
    expectSemanticError(t, "scalar passed to an array parameter", "void f(int a[]) { }\nf(1);", 2,
                        "expected int[] but found int");
    expectSemanticError(t, "array of another element type", "type P = 0..9;\nvoid f(P a[]) { }\nint b[2];\nf(b);",
                        4, "expected P[] but found int[2]");
    expectSemanticError(t, "float selector", "float x = 1.0;\nswitch (x) { }", 2, "switch selector");
    expectSemanticError(t, "case label of another type", "int n = 1;\nswitch (n) {\ncase \"a\": print(1);\n}", 3,
                        "does not match selector type int");
    expectSemanticError(t, "case label is a variable", "int n = 1;\nint k = 2;\nswitch (n) {\ncase k: print(1);\n}",
                        4, "must be a constant");
    expectSemanticError(t, "duplicate case label",
                        "enum E { A, B }\nE e = E.A;\nswitch (e) {\ncase E.A: print(1);\ncase E.A: print(2);\n}", 5,
                        "duplicate case label E.A");
    expectSemanticError(t, "two default labels", "int n = 1;\nswitch (n) {\ndefault: print(1);\ndefault: print(2);\n}",
                        4, "more than one default");
    expectSemanticError(t, "case label outside of the range", "type P = 0..9;\nP p;\nswitch (p) {\ncase 10: print(1);\n}",
                        4, "out of range 0..9");
}

void testPassOrder(TestRunner& t) {
    // Синтаксична помилка повідомляється раніше за семантичну, навіть якщо стоїть нижче.
    const Outcome o = analyze("print(undeclared);\nint a = ;");
    t.check(o.lexOk && o.parse.error && o.parse.error->line == 2 && !o.parse.semanticError,
            "syntax errors are reported before semantic errors", describe(o));
}

}  // namespace

void runSemanticTests(TestRunner& t) {
    testTypeRules(t);
    testValidPrograms(t);
    testNameErrors(t);
    testDeclarationErrors(t);
    testExpressionErrors(t);
    testStatementErrors(t);
    testCallAndSwitchErrors(t);
    testPassOrder(t);
}

}  // namespace minigroovy::test
