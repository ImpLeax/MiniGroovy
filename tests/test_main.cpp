// Точка входу тестів.
// Використання: minigroovy_tests.exe [каталог examples]

#include <filesystem>
#include <iostream>

#include "cil_tests.hpp"
#include "codegen_tests.hpp"
#include "lexer_tests.hpp"
#include "parser_tests.hpp"
#include "psm_tests.hpp"
#include "semantic_tests.hpp"

int main(int argc, char** argv) {
    minigroovy::test::TestRunner runner;
    minigroovy::test::runLexerTests(runner);
    minigroovy::test::runParserTests(runner);
    minigroovy::test::runSemanticTests(runner);
    minigroovy::test::runCodegenTests(runner);
    minigroovy::test::runPsmTests(runner);
    minigroovy::test::runCilTests(runner);
    if (argc > 1) {
        minigroovy::test::runExampleTests(runner, std::filesystem::path(argv[1]));
        minigroovy::test::runCilExampleTests(runner, std::filesystem::path(argv[1]));
    }

    std::cout << "Tests passed: " << (runner.total() - runner.failed()) << "/" << runner.total() << '\n';
    return runner.failed() == 0 ? 0 : 1;
}
