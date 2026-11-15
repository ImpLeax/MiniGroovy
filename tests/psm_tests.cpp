// Модульні тести віртуальної машини PSM на модулях, записаних вручну
// у форматі .postfix (зокрема в записі, який використовує PSM.py).

#include "psm_tests.hpp"

#include <format>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "psm/machine.hpp"

namespace minigroovy::test {

namespace {

struct Outcome {
    bool ok = false;
    std::string output;
    std::string error;
};

// Модулі: пари (ім'я, текст); перший — головний.
Outcome runModules(const std::vector<std::pair<std::string, std::string>>& modules, const std::string& input = "") {
    psm::MemorySource source;
    for (const auto& [name, text] : modules) source.add(name, text);
    std::istringstream in(input);
    std::ostringstream out;
    psm::Machine machine(source, in, out);
    const psm::RunResult result = machine.run(modules.front().first);
    return {result.ok, out.str(), result.error};
}

void expectOutput(TestRunner& t, const std::string& name, const std::vector<std::pair<std::string, std::string>>& modules,
                  const std::string& output, const std::string& input = "") {
    const Outcome outcome = runModules(modules, input);
    t.check(outcome.ok && outcome.output == output, name,
            std::format("expected \"{}\", got \"{}\" {}", output, outcome.output, outcome.error));
}

void expectError(TestRunner& t, const std::string& name, const std::vector<std::pair<std::string, std::string>>& modules,
                 const std::string& fragment) {
    const Outcome outcome = runModules(modules);
    t.check(!outcome.ok && outcome.error.find(fragment) != std::string::npos, name,
            std::format("expected error with \"{}\", got {}", fragment, outcome.ok ? "success" : outcome.error));
}

std::string program(const std::string& vars, const std::string& code, const std::string& extra = "") {
    return ".target: Postfix Machine\n.version: 0.3\n.vars(\n" + vars + "\n)\n" + extra + ".code(\n" + code + "\n)\n";
}

}  // namespace

void runPsmTests(TestRunner& t) {
    // Запис PSM.py: TRUE, JMP, ^ pow_op, коментарі, OUT з переведенням рядка.
    expectOutput(t, "psm: PSM.py style program",
                 {{"main", program("    a  int\n    f  float  // comment",
                                   "    a l-val\n    2 int\n    = assign_op\n"
                                   "    f l-val\n    a r-val\n    i2f conv\n    3.0 float\n    ^ pow_op\n    = assign_op\n"
                                   "    f r-val\n    OUT out_op\n    TRUE bool\n    OUT out_op\n"
                                   "    m1 label\n    JMP jump\n    \"skipped\" string\n    OUT out_op\n"
                                   "    m1 label\n    : colon",
                                   ".labels(\n    m1 17\n)\n")}},
                 "8.0\nTrue\n");
    expectOutput(t, "psm: labels are found in the code without .labels",
                 {{"main", program("    i int",
                                   "    i l-val\n    0 int\n    = assign_op\n    m1 label\n    : colon\n"
                                   "    i r-val\n    3 int\n    < rel_op\n    m2 label\n    JF jf\n"
                                   "    i r-val\n    WRITE out_op\n    i l-val\n    i r-val\n    1 int\n    + math_op\n"
                                   "    = assign_op\n    m1 label\n    JMP jump\n    m2 label\n    : colon")}},
                 "012");
    expectOutput(t, "psm: string literal with spaces, // and escapes",
                 {{"main", program("", "    \"a // b\\tc\\n\" string   // comment\n    WRITE out_op")}}, "a // b\tc\n");
    expectOutput(t, "psm: CALL, RET and global variables",
                 {{"main", program("    g int", "    g l-val\n    10 int\n    = assign_op\n    5 int\n    f CALL\n"
                                                "    WRITE out_op\n    g r-val\n    WRITE out_op",
                                   ".funcs(\n    f int 1\n)\n")},
                  {"main$f", program("    n int", "    g l-val\n    g r-val\n    1 int\n    + math_op\n    = assign_op\n"
                                                  "    n r-val\n    g r-val\n    * math_op\n    RET",
                                     ".globVarList(\n    g\n)\n")}},
                 "5511");
    expectOutput(t, "psm: nested function sees the enclosing frame",
                 {{"p", program("", "    f1 CALL\n    WRITE out_op", ".funcs(\n    f1 int 0\n)\n")},
                  {"p$f1", program("    c int", "    c l-val\n    7 int\n    = assign_op\n    f1$f2 CALL\n    RET",
                                   ".funcs(\n    f1$f2 int 0\n)\n")},
                  {"p$f1$f2", program("", "    c r-val\n    RET")}},
                 "7");
    expectOutput(t, "psm: input, conversions and string comparison",
                 {{"main", program("    s string",
                                   "    s l-val\n    INP inp_op\n    = assign_op\n    s r-val\n    \"7\" string\n"
                                   "    == rel_op\n    WRITE out_op\n    s r-val\n    s2i conv\n    i2s conv\n"
                                   "    \"!\" string\n    CAT cat_op\n    WRITE out_op")}},
                 "true7!", "7\n");
    expectOutput(t, "psm: arrays",
                 {{"main", program("    a int[3]", "    a l-val\n    ANEW arr_op\n    a r-val\n    2 int\n    9 int\n"
                                                    "    ASTORE arr_op\n    a r-val\n    2 int\n    ALOAD arr_op\n"
                                                    "    a r-val\n    0 int\n    ALOAD arr_op\n    + math_op\n"
                                                    "    WRITE out_op")}},
                 "9");

    expectError(t, "psm: uninitialized variable", {{"main", program("    x int", "    x r-val\n    OUT out_op")}},
                "use of uninitialized variable 'x'");
    expectError(t, "psm: unknown variable", {{"main", program("", "    y r-val\n    OUT out_op")}},
                "unknown variable 'y'");
    expectError(t, "psm: type mismatch in assignment",
                {{"main", program("    x int", "    x l-val\n    1.5 float\n    = assign_op")}}, "type mismatch");
    expectError(t, "psm: type mismatch in arithmetic",
                {{"main", program("", "    1 int\n    1.5 float\n    + math_op\n    POP stack_op")}}, "type mismatch");
    expectError(t, "psm: unknown label", {{"main", program("", "    m9 label\n    JMP jump")}}, "unknown label 'm9'");
    expectError(t, "psm: RET outside of a function", {{"main", program("", "    RET")}}, "RET outside of a function");
    expectError(t, "psm: operand stack must be empty at the end", {{"main", program("", "    1 int")}},
                "operand stack is not empty");
    expectError(t, "psm: missing function module",
                {{"main", program("", "    g CALL", ".funcs(\n    g void 0\n)\n")}}, "module file 'main$g.postfix' not found");
    expectError(t, "psm: unsupported instruction", {{"main", program("", "    1 integer")}}, "unsupported instruction");
    expectError(t, "psm: range check", {{"main", program("", "    5 int\n    0..3 chk_op\n    POP stack_op")}},
                "value 5 is out of range 0..3");

    t.check(psm::formatValue(2.75, true) == "2.75" && psm::formatValue(512.0, true) == "512.0" &&
                psm::formatValue(0.5, true) == "0.5" && psm::formatValue(1e16, true) == "1e+16" &&
                psm::formatValue(true, false) == "True" && psm::formatValue(true, true) == "true",
            "psm: value formatting");
}

}  // namespace minigroovy::test
