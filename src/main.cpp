// Транслятор MiniGroovy: лексичний (КП1), синтаксичний (КП2) і семантичний (КП3) аналізатори
// та генерування постфіксного коду (ПОЛІЗ) для віртуальної машини PSM (КП4)
// або коду CIL для віртуальної машини CLR (КП5).
//
// Використання:  minigroovy.exe [--trace] [--parse-trace] [--target psm|clr] [-o <каталог>] <file.mgy>
//                --trace        — покроково показати роботу діаграми станів
//                --parse-trace  — показати журнал рекурсивного спуску
//                --target psm   — ПОЛІЗ, файли .postfix для PSM (за замовчуванням)
//                --target clr   — код CIL, файл .il для асемблера ilasm і CLR
//                -o <каталог>   — куди записати результат (за замовчуванням
//                                 підкаталог postfix або il поруч із вихідним файлом)
// Коди виходу:   0 — трансляція успішна, 1 — лексична помилка,
//                2 — неправильні аргументи, файл не прочитано або не записано,
//                3 — синтаксична помилка, 4 — семантична помилка.

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

#include "cil/cil.hpp"
#include "lexer/lexer.hpp"
#include "parser/parser.hpp"
#include "report/report.hpp"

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

constexpr std::string_view kSourceExtension = ".mgy";

void printUsage(std::ostream& out) {
    out << "MiniGroovy translator to postfix code (PSM) and CIL (CLR)\n"
        << "Usage: minigroovy [--trace] [--parse-trace] [--target psm|clr] [-o <directory>] <file"
        << kSourceExtension << ">\n"
        << "Prints the symbol table, the identifier table and the constant table,\n"
        << "checks the syntax of the program by recursive descent, then checks\n"
        << "declarations, scopes and types, prints the name table and translates\n"
        << "the program to postfix code for the PSM (one .postfix file per module)\n"
        << "or to CIL for the CLR (one .il file for the ilasm assembler).\n"
        << "  --trace         show every step of the state diagram before the tables\n"
        << "  --parse-trace   show every call of the recursive descent parser\n"
        << "  --target psm    write postfix code for the PSM (default)\n"
        << "  --target clr    write CIL code for the CLR\n"
        << "  -o <directory>  where to write the result (default: postfix or il next to the source)\n";
}

// Ім'я програми — ім'я головного модуля ПОЛІЗ. Символи, яких немає в
// ідентифікаторах, замінюються на '_', бо '$' розділяє модуль і функцію.
std::string programName(const std::filesystem::path& path) {
    std::string name = path.stem().string();
    for (char& c : name) {
        const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        if (!allowed) c = '_';
    }
    return name.empty() ? "program" : name;
}

// Кожен модуль — окремий файл .postfix в одному каталозі, як вимагає PSM.
bool savePostfixProgram(const minigroovy::PostfixProgram& program, const std::filesystem::path& directory) {
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    std::string saved;
    for (const minigroovy::PostfixModule& module : program.modules) {
        const std::filesystem::path file = directory / module.fileName();
        std::ofstream out(file, std::ios::binary);
        if (out) minigroovy::writeModule(out, module);
        if (!out) {
            std::cerr << "Error: cannot write file '" << file.string() << "'\n";
            return false;
        }
        saved += (saved.empty() ? "" : ", ") + module.fileName();
    }
    std::cout << "\nTranslator: postfix code saved to " << directory.string() << ": " << saved << '\n';
    return true;
}

// Код CIL — один файл <програма>.il. UTF-8 з BOM: так ilasm правильно читає
// рядкові літерали з не-ASCII символами.
bool saveCilProgram(const std::string& name, const std::string& code, const std::filesystem::path& directory) {
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    const std::filesystem::path file = directory / (name + ".il");
    std::ofstream out(file, std::ios::binary);
    if (out) out << "\xEF\xBB\xBF" << code;
    if (!out) {
        std::cerr << "Error: cannot write file '" << file.string() << "'\n";
        return false;
    }
    std::cout << "\nTranslator: CIL code saved to " << file.string() << '\n';
    return true;
}

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    // Текст програми — UTF-8; без цього кирилиця в повідомленнях про помилки
    // відображалася б у консолі Windows некоректно.
    SetConsoleOutputCP(CP_UTF8);
#endif

    bool trace = false;
    bool parseTrace = false;
    const char* fileArg = nullptr;
    const char* outputArg = nullptr;
    bool clr = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            printUsage(std::cout);
            return 0;
        }
        if (arg == "--trace") {
            trace = true;
        } else if (arg == "--parse-trace") {
            parseTrace = true;
        } else if (arg == "--target" && i + 1 < argc &&
                   (std::string_view(argv[i + 1]) == "psm" || std::string_view(argv[i + 1]) == "clr")) {
            clr = std::string_view(argv[++i]) == "clr";
        } else if (arg == "-o" && i + 1 < argc) {
            outputArg = argv[++i];
        } else if (fileArg == nullptr && !arg.starts_with('-')) {
            fileArg = argv[i];
        } else {
            printUsage(std::cerr);
            return 2;
        }
    }
    if (fileArg == nullptr) {
        printUsage(std::cerr);
        return 2;
    }

    const std::filesystem::path path(fileArg);
    // binary — щоб ОС не перетворювала CR LF: кінці рядків обробляє сам автомат.
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::cerr << "Error: cannot open file '" << path.string() << "'\n";
        return 2;
    }
    if (path.extension() != kSourceExtension) {
        std::cerr << "Warning: MiniGroovy source files are expected to have the " << kSourceExtension
                  << " extension\n";
    }

    std::ostringstream text;
    text << file.rdbuf();

    minigroovy::Lexer lexer(text.str(), trace ? &std::cout : nullptr);
    const minigroovy::LexResult result = lexer.run();
    if (trace) std::cout << '\n';

    minigroovy::printTokenTable(std::cout, result);
    if (result.ok()) {
        std::cout << '\n';
        minigroovy::printIdentifierTable(std::cout, result);
        std::cout << '\n';
        minigroovy::printConstantTable(std::cout, result);
    }
    std::cout << '\n';
    minigroovy::printSummary(std::cout, result);

    if (!result.ok()) return 1;

    std::cout << '\n';
    minigroovy::Parser parser(result.tokens, parseTrace ? &std::cout : nullptr);
    parser.setProgramName(programName(path));
    const minigroovy::ParseResult parsed = parser.run();
    minigroovy::printParseSummary(std::cout, parsed);
    if (parsed.error) return 3;

    // Семантичний аналіз виконано другим проходом парсера.
    std::cout << '\n';
    if (!parsed.semanticError) {
        minigroovy::printNameTable(std::cout, parser.symbols());
        std::cout << '\n';
    }
    minigroovy::printSemanticSummary(std::cout, parsed);
    if (parsed.semanticError) return 4;

    // Трансляцію у ПОЛІЗ виконано тим самим другим проходом.
    std::cout << '\n';
    if (clr) {
        // КП5: ПОЛІЗ перекладається у CIL запис за записом.
        std::string code;
        try {
            code = minigroovy::translateToCil(parser.program());
        } catch (const minigroovy::CilError& error) {
            std::cerr << "Error: CIL translation failed: " << error.what() << '\n';
            return 2;
        }
        std::cout << "Translator: translation to CIL completed successfully\n\n" << code;
        const std::filesystem::path outputDir =
            outputArg != nullptr ? std::filesystem::path(outputArg) : path.parent_path() / "il";
        return saveCilProgram(parser.program().name, code, outputDir) ? 0 : 2;
    }
    minigroovy::printPostfixProgram(std::cout, parser.program());
    const std::filesystem::path outputDir =
        outputArg != nullptr ? std::filesystem::path(outputArg) : path.parent_path() / "postfix";
    return savePostfixProgram(parser.program(), outputDir) ? 0 : 2;
}
