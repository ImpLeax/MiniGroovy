// Тести трансляції у CIL. Точний код перевіряється без зовнішніх програм;
// збирання (ilasm) і виконання на CLR — лише якщо встановлено .NET Framework 4.

#include "cil_tests.hpp"

#include <cstdlib>
#include <format>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "cil/cil.hpp"
#include "pipeline.hpp"

namespace minigroovy::test {

namespace {

// ---------------------------------------------------------------------------
// Точний код
// ---------------------------------------------------------------------------

std::string trim(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

// Інструкції та мітки методу без коментарів і директив.
std::vector<std::string> methodCode(const std::string& cil, const std::string& method) {
    std::vector<std::string> code;
    std::istringstream in(cil);
    std::string line;
    bool inside = false;
    while (std::getline(in, line)) {
        if (!inside) {
            inside = line.find(".method") != std::string::npos && line.find(method) != std::string::npos;
            // Заголовок функції займає два рядки: ім'я — у другому.
            if (!inside && line.find(".method") != std::string::npos && std::getline(in, line)) {
                inside = line.find(method + "(") != std::string::npos;
            }
            continue;
        }
        if (line.find("} // end of method") != std::string::npos) break;
        const auto comment = line.find("//");
        const std::string text = trim(comment == std::string::npos ? line : line.substr(0, comment));
        if (text.empty() || text.starts_with('.') || text == "{" || text == "}" || text.starts_with('[')) continue;
        code.push_back(text);
    }
    return code;
}

std::string joinLines(const std::vector<std::string>& lines) {
    std::string text;
    for (const std::string& line : lines) text += (text.empty() ? "" : " | ") + line;
    return text;
}

// Код методу має містити послідовність інструкцій expected (підряд).
void expectCil(TestRunner& t, const std::string& name, const std::string& source, const std::string& method,
               const std::vector<std::string>& expected) {
    const Compiled compiled = compile(source);
    std::string actual = compiled.error;
    bool ok = false;
    if (compiled.ok) {
        try {
            const std::vector<std::string> code = methodCode(translateToCil(compiled.program), method);
            actual = joinLines(code);
            ok = actual.find(joinLines(expected)) != std::string::npos;
        } catch (const CilError& error) {
            actual = error.what();
        }
    }
    t.check(ok, name, std::format("expected ... {} ...\n       got {}", joinLines(expected), actual));
}

void testExactCode(TestRunner& t) {
    expectCil(t, "cil: assignment stores through the variable address", "int a = 1;", "Main",
              {"ldloca 'a'", "ldc.i4 1", "stind.i4"});
    expectCil(t, "cil: int addition is checked for overflow by CLR", "int a = 1; a = a + 2;", "Main",
              {"ldloca 'a'", "ldloc 'a'", "ldc.i4 2", "add.ovf", "stind.i4"});
    expectCil(t, "cil: float arithmetic uses float64", "float x = 1.5; x = x * 2.0;", "Main",
              {"ldloca 'x'", "ldloc 'x'", "ldc.r8 2.0", "mul", "stind.r8"});
    expectCil(t, "cil: SWAP i2f SWAP converts the left operand through a temporary",
              "int a = 2; float x = a * 1.5;", "Main",
              {"ldloc 'a'", "ldc.r8 1.5", "stloc 'tmp@float64'", "conv.r8", "ldloc 'tmp@float64'", "mul", "stind.r8"});
    expectCil(t, "cil: if-else becomes brfalse and br", "int a = 1; if (a > 0) { print(1); } else { print(2); }",
              "Main",
              {"ldloc 'a'", "ldc.i4 0", "cgt", "brfalse m1", "ldc.i4 1", "call void Program::'<rt>WriteInt'(int32)",
               "br m2", "m1:", "ldc.i4 2", "call void Program::'<rt>WriteInt'(int32)", "m2:"});
    expectCil(t, "cil: <= is the negation of cgt", "int a = 1; boolean b = a <= 2;", "Main",
              {"ldloc 'a'", "ldc.i4 2", "cgt", "ldc.i4.0", "ceq", "stind.i1"});
    expectCil(t, "cil: string == calls String::op_Equality", "String s = \"a\"; boolean b = s == \"b\";", "Main",
              {"ldloc 's'", "ldstr \"b\"", "call bool [mscorlib]System.String::op_Equality(string, string)",
               "stind.i1"});
    expectCil(t, "cil: && keeps the left value for the short circuit", "boolean a = true; boolean b = a && false;",
              "Main", {"ldloc 'a'", "dup", "brfalse m1", "pop", "ldc.i4.0", "m1:", "stind.i1"});
    expectCil(t, "cil: range type store is checked", "type P = 0..10; P p; int x = 5; p = x;", "Main",
              {"ldloca 'p'", "ldloc 'x'", "ldc.i4 0", "ldc.i4 10", "call int32 Program::'<rt>Check'(int32, int32, int32)",
               "stind.i4"});
    expectCil(t, "cil: array creation, store and load", "int a[3]; a[1] = 5; print(a[1]);", "Main",
              {"ldloca 'a'", "ldc.i4 3", "newarr int32", "stind.ref", "ldloc 'a'", "ldc.i4 1", "ldc.i4 5", "stelem.i4",
               "ldloc 'a'", "ldc.i4 1", "ldelem.i4"});
    expectCil(t, "cil: function reads a parameter and a global field",
              "int g = 1; int f(int p) { return p + g; } print(f(2));", "'<Main>f'",
              {"call void Program::'<rt>Enter'()", "ldarg 'p'", "ldsfld int32 Program::'g'", "add.ovf",
               "call void Program::'<rt>Leave'()", "ret"});
    expectCil(t, "cil: call passes arguments on the stack", "int g = 1; int f(int p) { return p + g; } print(f(2));",
              "Main", {"ldc.i4 2", "call int32 Program::'<Main>f'(int32)", "call void Program::'<rt>WriteInt'(int32)"});
    expectCil(t, "cil: read() and int(...)", "int n = int(read());", "Main",
              {"ldloca 'n'", "call string Program::'<rt>Read'()", "call int32 Program::'<rt>ToInt'(string)",
               "stind.i4"});

    // Глобальна змінна, доступна функції, — статичне поле; інша — локальна змінна Main.
    const Compiled compiled = compile("int g = 1; int h = 2; void f() { g = 3; } f(); print(h);");
    const std::string cil = compiled.ok ? translateToCil(compiled.program) : compiled.error;
    t.check(cil.find(".field private static int32 'g'") != std::string::npos &&
                cil.find(".field private static int32 'h'") == std::string::npos &&
                cil.find("[0] int32 'h'") != std::string::npos,
            "cil: only globals used by functions become static fields", cil.substr(0, 1200));
}

// ---------------------------------------------------------------------------
// Збирання та виконання на CLR
// ---------------------------------------------------------------------------

std::filesystem::path ilasmPath() {
    const char* windir = std::getenv("WINDIR");
    const std::filesystem::path root = windir != nullptr ? windir : "C:\\Windows";
    for (const char* framework : {"Framework64", "Framework"}) {
        const std::filesystem::path path = root / "Microsoft.NET" / framework / "v4.0.30319" / "ilasm.exe";
        if (std::filesystem::exists(path)) return path;
    }
    return {};
}

std::string readBinary(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

std::string withoutCarriageReturns(std::string text) {
    std::erase(text, '\r');
    return text;
}

struct ClrRun {
    bool assembled = false;
    int exitCode = -1;
    std::string output;  // stdout і stderr програми
    std::string log;     // повідомлення ilasm, якщо збирання не вдалося
};

// cmd.exe знімає зовнішні лапки, тому вся команда додатково береться в лапки.
int runCommand(const std::string& command) { return std::system(("\"" + command + "\"").c_str()); }

ClrRun runOnClr(const PostfixProgram& program, const std::string& input) {
    ClrRun result;
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "minigroovy_cil_tests";
    std::filesystem::create_directories(dir);
    const std::filesystem::path il = dir / (program.name + ".il");
    const std::filesystem::path exe = dir / (program.name + ".exe");
    const std::filesystem::path log = dir / (program.name + ".log");
    const std::filesystem::path in = dir / (program.name + ".in");
    const std::filesystem::path out = dir / (program.name + ".out");
    std::filesystem::remove(exe);
    {
        std::ofstream file(il, std::ios::binary);
        file << "\xEF\xBB\xBF" << translateToCil(program);
        std::ofstream inputFile(in, std::ios::binary);
        inputFile << input;
    }
    const int code = runCommand(std::format("\"{}\" /exe /quiet /output=\"{}\" \"{}\" > \"{}\" 2>&1",
                                            ilasmPath().string(), exe.string(), il.string(), log.string()));
    result.assembled = code == 0 && std::filesystem::exists(exe);
    if (!result.assembled) {
        result.log = readBinary(log);
        return result;
    }
    result.exitCode = runCommand(std::format("\"{}\" < \"{}\" > \"{}\" 2>&1", exe.string(), in.string(), out.string()));
    result.output = withoutCarriageReturns(readBinary(out));
    return result;
}

// Програма на CLR дає той самий вивід, що й на власній PSM.
void expectSameAsPsm(TestRunner& t, const std::string& name, const PostfixProgram& program, const std::string& input) {
    const Execution psm = execute(program, input);
    ClrRun clr;
    try {
        clr = runOnClr(program, input);
    } catch (const CilError& error) {
        clr.log = error.what();
    }
    std::string expected = psm.output;
    bool ok = clr.assembled;
    if (psm.ok) {
        ok = ok && clr.exitCode == 0 && clr.output == expected;
    } else {
        // Помилка виконання: вивід до помилки однаковий, далі — повідомлення CLR і код 1.
        ok = ok && clr.exitCode == 1 && clr.output.starts_with(expected) &&
             clr.output.find("CLR: runtime error: ") != std::string::npos;
        expected += "...CLR: runtime error: ... (PSM: " + psm.error + ")";
    }
    t.check(ok, name,
            std::format("expected \"{}\"\n       got exit {} \"{}\" {}", expected, clr.exitCode, clr.output, clr.log));
}

void expectSameAsPsm(TestRunner& t, const std::string& name, const std::string& source,
                     const std::string& input = "") {
    const Compiled compiled = compile(source, "clr_test");
    if (!compiled.ok) {
        t.check(false, name, compiled.error);
        return;
    }
    expectSameAsPsm(t, name, compiled.program, input);
}

void testClrRuns(TestRunner& t) {
    expectSameAsPsm(t, "clr: arithmetic and float formatting",
                    "int a = 7; float x = a / 2; print(x); print(\" \"); print(1.0); print(\" \"); print(2 ** 10);"
                    "print(\" \"); print(-a * 3); print(\" \"); print(0.1 + 0.2); print(\"\\n\");");
    expectSameAsPsm(t, "clr: booleans, comparisons and short circuit",
                    "int a = 3; boolean b = a > 2 && a != 5 || false; print(b); print(!b); print(a <= 3);"
                    "print(2.5 >= 2.5); print(\"\\n\");");
    expectSameAsPsm(t, "clr: switch with fall through, break and default",
                    "int k = 2; switch (k) { case 1: print(\"one\"); case 2: print(\"two\"); case 3: print(\"three\");"
                    "break; default: print(\"other\"); } print(\"\\n\");");
    expectSameAsPsm(t, "clr: for, while and break",
                    "int s = 0; for (int i = 0; i < 10; i = i + 1) { if (i == 6) { break; } s = s + i; }"
                    "while (s > 3) { s = s - 4; } print(s);");
    expectSameAsPsm(t, "clr: recursion and an array passed by reference",
                    "int fact(int n) { if (n < 2) { return 1; } return n * fact(n - 1); }"
                    "void fill(int a[], int v) { for (int i = 0; i < 3; i = i + 1) { a[i] = v + i; } }"
                    "int arr[3]; fill(arr, 10); print(fact(6)); print(\" \"); print(arr[0] + arr[2]);");
    expectSameAsPsm(t, "clr: strings, escapes and string arrays",
                    "String s[2]; s[1] = \"x\\ty\"; print(s[0] == \"\"); print(\" \"); print(s[1]);"
                    "print(\"\\\"q\\\" \\\\ end\\n\");");
    expectSameAsPsm(t, "clr: read and conversions", "String line = read(); int n = int(line); float f = float(read());"
                    "print(n * 2); print(\" \"); print(f + n); print(\" \"); print(int(f));",
                    "21\n2.75\n");
    expectSameAsPsm(t, "clr: enum and range type", "enum Color { RED, GREEN } type P = 0..10;"
                    "Color c = Color.GREEN; P p = 4; p = p + 6; if (c == Color.GREEN) { print(p); }");
    expectSameAsPsm(t, "clr: division by zero is a runtime error", "float z = 0.0; print(\"a\"); print(1.0 / z);");
    expectSameAsPsm(t, "clr: range check is a runtime error", "type P = 0..10; int x = 11; P p = 0; p = x;");
    expectSameAsPsm(t, "clr: wrong number in int() is a runtime error", "print(int(\"12a\"));");
}

std::string readSource(const std::filesystem::path& path) { return readBinary(path); }

}  // namespace

void runCilTests(TestRunner& t) {
    testExactCode(t);
    if (ilasmPath().empty()) {
        std::cout << "[SKIP] CLR tests: ilasm.exe of .NET Framework 4 is not found\n";
        return;
    }
    testClrRuns(t);
}

void runCilExampleTests(TestRunner& t, const std::filesystem::path& examplesDir) {
    if (ilasmPath().empty()) return;
    std::vector<std::filesystem::path> files;
    for (const char* name : {"base.mgy", "functions.mgy", "scopes.mgy", "translation.mgy", "nested.mgy"}) {
        files.push_back(examplesDir / name);
    }
    const std::filesystem::path runtimeErrorsDir = examplesDir / "runtime_errors";
    if (std::filesystem::exists(runtimeErrorsDir)) {
        for (const auto& entry : std::filesystem::directory_iterator(runtimeErrorsDir)) {
            if (entry.path().extension() == ".mgy") files.push_back(entry.path());
        }
    }
    for (const std::filesystem::path& path : files) {
        const Compiled compiled = compile(readSource(path), path.stem().string());
        const std::string name = "example " + path.filename().string() + " runs on CLR as on PSM";
        if (!compiled.ok) {
            t.check(false, name, compiled.error);
            continue;
        }
        expectSameAsPsm(t, name, compiled.program, path.stem() == "base" ? "3\n" : "");
    }
}

}  // namespace minigroovy::test
