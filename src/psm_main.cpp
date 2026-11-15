// Віртуальна постфіксна машина PSM: виконання програм у ПОЛІЗ (КП4).
//
// Використання:  psm.exe -p <каталог> -m <модуль> [-d]
//                -p, --path   — каталог із файлами .postfix
//                -m, --module — ім'я головного модуля без розширення
//                -d, --debug  — налагоджувальний протокол: інструкції, стек, виклики
// Коди виходу:   0 — програму виконано, 1 — помилка виконання,
//                2 — неправильні аргументи або модуль не знайдено.

#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>

#include "psm/machine.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

void printUsage(std::ostream& out) {
    out << "Postfix Stack Machine (PSM)\n"
        << "Usage: psm -p <directory> -m <module> [-d]\n"
        << "  -p, --path     directory with .postfix files\n"
        << "  -m, --module   name of the main module without the .postfix extension\n"
        << "  -d, --debug    print every executed instruction and the operand stack\n";
}

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    // Рядки програми — UTF-8, зокрема введені з клавіатури.
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif

    std::string path;
    std::string module;
    bool debug = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            printUsage(std::cout);
            return 0;
        }
        if ((arg == "-p" || arg == "--path") && i + 1 < argc) {
            path = argv[++i];
        } else if ((arg == "-m" || arg == "--module") && i + 1 < argc) {
            module = argv[++i];
        } else if (arg == "-d" || arg == "--debug") {
            debug = true;
        } else {
            printUsage(std::cerr);
            return 2;
        }
    }
    if (path.empty() || module.empty()) {
        printUsage(std::cerr);
        return 2;
    }
    if (!std::filesystem::is_directory(path)) {
        std::cout << "PSM: directory '" << path << "' not found\n";
        return 2;
    }
    if (!std::filesystem::is_regular_file(std::filesystem::path(path) / (module + ".postfix"))) {
        std::cout << "PSM: file '" << module << ".postfix' not found in '" << path << "'\n";
        return 2;
    }

    const minigroovy::psm::DirectorySource source{std::filesystem::path(path)};
    minigroovy::psm::Machine machine(source, std::cin, std::cout, debug ? &std::cout : nullptr);
    const minigroovy::psm::RunResult result = machine.run(module);
    if (!result.ok) {
        if (!machine.atLineStart()) std::cout << '\n';
        std::cout << "PSM: runtime error: " << result.error << '\n';
        std::cout << "PSM: execution aborted\n";
        return 1;
    }
    if (debug) std::cout << (machine.atLineStart() ? "" : "\n") << "PSM: execution completed successfully\n";
    return 0;
}
