#include "postfix/postfix.hpp"

#include <algorithm>
#include <format>

namespace minigroovy {

namespace {

// Ширина першої колонки секції — довжина найдовшого імені, щоб файл читався як таблиця.
template <typename Range, typename Get>
std::size_t columnWidth(const Range& items, Get get, std::size_t minimum) {
    std::size_t width = minimum;
    for (const auto& item : items) width = std::max(width, get(item).size());
    return width;
}

}  // namespace

std::string instructionText(const Instruction& instruction) {
    if (instruction.token.empty()) return instruction.lexeme;
    return instruction.lexeme + " " + instruction.token;
}

void writeModule(std::ostream& out, const PostfixModule& module) {
    out << ".target: Postfix Machine\n";
    out << ".version: 0.3\n";

    if (!module.vars.empty()) {
        const std::size_t w = columnWidth(module.vars, [](const PostfixVar& v) -> const std::string& { return v.name; }, 8);
        out << "\n.vars(\n";
        for (const PostfixVar& var : module.vars) out << std::format("    {:<{}}  {}\n", var.name, w, var.type);
        out << ")\n";
    }

    if (!module.globals.empty()) {
        out << "\n.globVarList(\n";
        for (const std::string& name : module.globals) out << "    " << name << '\n';
        out << ")\n";
    }

    if (!module.labels.empty()) {
        out << "\n.labels(\n";
        for (const auto& [name, value] : module.labels) out << std::format("    {:<8}  {}\n", name, value);
        out << ")\n";
    }

    if (!module.funcs.empty()) {
        const std::size_t w =
            columnWidth(module.funcs, [](const PostfixFunction& f) -> const std::string& { return f.name; }, 8);
        out << "\n.funcs(\n";
        for (const PostfixFunction& f : module.funcs) {
            out << std::format("    {:<{}}  {:<6}  {}\n", f.name, w, f.type, f.arity);
        }
        out << ")\n";
    }

    // Рядок «.code(» без інших символів: так його шукає і PSM.py.
    const std::size_t w =
        columnWidth(module.code, [](const Instruction& i) -> const std::string& { return i.lexeme; }, 8);
    out << "\n.code(\n";
    for (const Instruction& instruction : module.code) {
        if (instruction.token.empty()) {
            out << "    " << instruction.lexeme << '\n';
        } else {
            out << std::format("    {:<{}}  {}\n", instruction.lexeme, w, instruction.token);
        }
    }
    out << ")\n";
}

}  // namespace minigroovy
