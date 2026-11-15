#include "report/report.hpp"

#include <algorithm>
#include <format>
#include <string>
#include <string_view>

#include "lexer/token.hpp"
#include "semantic/types.hpp"

namespace minigroovy {

namespace {

// Ширина стовпця «лексема»: за найдовшою лексемою, але в розумних межах.
constexpr std::size_t kMinLexemeWidth = 8;
constexpr std::size_t kMaxLexemeWidth = 32;

// Керівні символи у значеннях рядкових констант показуємо як \n, \t, \r.
std::string escapeForDisplay(std::string_view text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            default: out += c; break;
        }
    }
    return out;
}

template <typename Range, typename Projection>
std::size_t columnWidth(const Range& rows, Projection lexemeOf) {
    std::size_t width = kMinLexemeWidth;
    for (const auto& row : rows) width = std::max(width, lexemeOf(row).size());
    return std::min(width, kMaxLexemeWidth);
}

void printRule(std::ostream& out, std::size_t width) { out << std::string(width, '-') << '\n'; }

// Стовпець «Type» таблиці імен: для функції — сигнатура, для користувацьких типів — прочерк.
std::string symbolType(const Symbol& s) {
    if (s.kind == SymbolKind::Enum || s.kind == SymbolKind::Range) return "-";
    if (s.kind != SymbolKind::Function || s.function == nullptr) return typeName(s.type);
    std::string text = typeName(s.function->returnType) + "(";
    for (std::size_t i = 0; i < s.function->params.size(); ++i) {
        if (i > 0) text += ", ";
        text += typeName(s.function->params[i].type);
    }
    return text + ")";
}

// Стовпець «Value»: значення константи, елементи перелічення або межі діапазону.
std::string symbolValue(const Symbol& s) {
    if (s.kind == SymbolKind::Enum && s.userType != nullptr) {
        std::string text;
        for (const std::string& item : s.userType->items) text += (text.empty() ? "" : ", ") + item;
        return text;
    }
    if (s.kind == SymbolKind::Range && s.userType != nullptr) {
        return std::format("{}..{}", s.userType->low, s.userType->high);
    }
    return s.value ? escapeForDisplay(valueText(*s.value)) : "";
}

}  // namespace

void printTokenTable(std::ostream& out, const LexResult& result) {
    const std::size_t w = columnWidth(result.tokens, [](const Token& t) -> const std::string& { return t.lexeme; });
    const std::string header = std::format("{:>5}  {:>5}  {:<{}}  {:<10}  {:>4}  {:>5}", "#", "Line", "Lexeme", w,
                                           "Token", "Code", "Index");
    out << "Symbol table (tableOfSymb)\n" << header << '\n';
    printRule(out, header.size());

    int number = 0;
    for (const Token& t : result.tokens) {
        std::string row = std::format("{:>5}  {:>5}  {:<{}}  {:<10}  {:>4}", ++number, t.line, t.lexeme, w,
                                      tokenTypeName(t.type), t.code);
        if (t.index > 0) row += std::format("  {:>5}", t.index);
        out << row << '\n';
    }
}

void printIdentifierTable(std::ostream& out, const LexResult& result) {
    out << "Identifier table (tableOfId)\n" << std::format("{:>5}  {}\n", "Index", "Identifier");
    printRule(out, 24);
    for (std::size_t i = 0; i < result.identifiers.size(); ++i) {
        out << std::format("{:>5}  {}\n", i + 1, result.identifiers[i]);
    }
}

void printConstantTable(std::ostream& out, const LexResult& result) {
    const std::size_t w =
        columnWidth(result.constants, [](const ConstantEntry& c) -> const std::string& { return c.lexeme; });
    const std::string header = std::format("{:>5}  {:<{}}  {:<8}  {}", "Index", "Lexeme", w, "Token", "Value");
    out << "Constant table (tableOfConst)\n" << header << '\n';
    printRule(out, header.size());
    for (const ConstantEntry& c : result.constants) {
        out << std::format("{:>5}  {:<{}}  {:<8}  {}\n", c.index, c.lexeme, w, tokenTypeName(c.type),
                           escapeForDisplay(c.value));
    }
}

void printSummary(std::ostream& out, const LexResult& result) {
    if (result.ok()) {
        out << "Lexer: lexical analysis completed successfully\n";
        return;
    }
    const LexicalError& e = *result.error;
    out << std::format("Lexer: error at line {}, column {}: {}\n", e.line, e.column, e.message);
    out << std::format("Lexer: lexical analysis aborted in state {}\n", static_cast<int>(e.state));
}

void printParseSummary(std::ostream& out, const ParseResult& result) {
    if (!result.error) {
        out << "Parser: syntax analysis completed successfully\n";
        return;
    }
    const SyntaxError& e = *result.error;
    out << std::format("Parser: error at line {}, column {}: {}\n", e.line, e.column, e.message);
    out << "Parser: syntax analysis aborted\n";
}

void printNameTable(std::ostream& out, const SymbolTable& table) {
    const auto& symbols = table.symbols();
    const std::size_t nameWidth = columnWidth(symbols, [](const Symbol& s) -> const std::string& { return s.name; });
    std::size_t typeWidth = 6;
    for (const Symbol& s : symbols) typeWidth = std::max(typeWidth, symbolType(s).size());
    const std::string header = std::format("{:>5}  {:>5}  {:<{}}  {:<9}  {:<{}}  {:>5}  {:<6}  {}", "#", "Line",
                                           "Name", nameWidth, "Kind", "Type", typeWidth, "Level", "Scope", "Value");
    out << "Name table (tableOfNames)\n" << header << '\n';
    printRule(out, header.size());

    int number = 0;
    for (const Symbol& s : symbols) {
        const std::string row =
            std::format("{:>5}  {:>5}  {:<{}}  {:<9}  {:<{}}  {:>5}  {:<6}  {}", ++number, s.line, s.name, nameWidth,
                        symbolKindName(s.kind), symbolType(s), typeWidth, s.level, s.scope, symbolValue(s));
        // Без пробілів у кінці рядка, якщо значення немає.
        out << row.substr(0, row.find_last_not_of(' ') + 1) << '\n';
    }
}

void printSemanticSummary(std::ostream& out, const ParseResult& result) {
    if (!result.semanticError) {
        out << "Semantic: semantic analysis completed successfully\n";
        return;
    }
    const SemanticError& e = *result.semanticError;
    out << std::format("Semantic: error at line {}, column {}: {}\n", e.line, e.column, e.message);
    out << "Semantic: semantic analysis aborted\n";
}

void printPostfixProgram(std::ostream& out, const PostfixProgram& program) {
    out << "Translator: translation to postfix code completed successfully\n";
    for (const PostfixModule& module : program.modules) {
        out << std::format("\nModule {} ({})\n", module.name, module.fileName());

        std::string vars;
        for (const PostfixVar& var : module.vars) {
            vars += std::format("{}{} {}", vars.empty() ? "" : ", ", var.name, var.type);
        }
        out << "Variables: " << (vars.empty() ? "-" : vars) << '\n';
        if (!module.globals.empty()) {
            std::string globals;
            for (const std::string& name : module.globals) globals += (globals.empty() ? "" : ", ") + name;
            out << "Global variables: " << globals << '\n';
        }
        if (!module.funcs.empty()) {
            std::string funcs;
            for (const PostfixFunction& f : module.funcs) {
                funcs += std::format("{}{} {} {}", funcs.empty() ? "" : ", ", f.name, f.type, f.arity);
            }
            out << "Functions: " << funcs << '\n';
        }

        if (!module.labels.empty()) {
            const std::string header = std::format("{:<8}  {:>5}", "Label", "Value");
            out << "Label table (tableOfLabel)\n" << header << '\n';
            printRule(out, header.size());
            for (const auto& [label, value] : module.labels) out << std::format("{:<8}  {:>5}\n", label, value);
        }

        const std::size_t w =
            columnWidth(module.code, [](const Instruction& i) -> const std::string& { return i.lexeme; });
        const std::string header = std::format("{:>5}  {:<{}}  {}", "#", "Lexeme", w, "Token");
        out << "Postfix code (postfixCode)\n" << header << '\n';
        printRule(out, header.size() + 4);
        for (std::size_t i = 0; i < module.code.size(); ++i) {
            const Instruction& instruction = module.code[i];
            const std::string row = std::format("{:>5}  {:<{}}  {}", i, instruction.lexeme, w, instruction.token);
            out << row.substr(0, row.find_last_not_of(' ') + 1) << '\n';
        }
    }
}

}  // namespace minigroovy
