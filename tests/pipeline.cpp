#include "pipeline.hpp"

#include <format>
#include <sstream>

#include "lexer/lexer.hpp"
#include "parser/parser.hpp"
#include "psm/machine.hpp"

namespace minigroovy::test {

Compiled compile(const std::string& source, const std::string& name) {
    Compiled result;
    const LexResult lexed = Lexer(source).run();
    if (!lexed.ok()) {
        result.error = std::format("lexical error at line {}: {}", lexed.error->line, lexed.error->message);
        return result;
    }
    Parser parser(lexed.tokens);
    parser.setProgramName(name);
    const ParseResult parsed = parser.run();
    if (parsed.error) {
        result.error = std::format("syntax error at line {}: {}", parsed.error->line, parsed.error->message);
    } else if (parsed.semanticError) {
        result.error = std::format("semantic error at line {}: {}", parsed.semanticError->line,
                                   parsed.semanticError->message);
    } else {
        result.ok = true;
        result.program = parser.program();
    }
    return result;
}

Execution execute(const PostfixProgram& program, const std::string& input) {
    // Модулі проходять через текстовий формат .postfix, як під час запуску psm.exe.
    psm::MemorySource source;
    for (const PostfixModule& module : program.modules) {
        std::ostringstream text;
        writeModule(text, module);
        source.add(module.name, text.str());
    }
    std::istringstream in(input);
    std::ostringstream out;
    psm::Machine machine(source, in, out);
    const psm::RunResult result = machine.run(program.name);
    return {result.ok, out.str(), result.error};
}

Execution compileAndRun(const std::string& source, const std::string& input) {
    const Compiled compiled = compile(source);
    if (!compiled.ok) return {false, {}, compiled.error};
    return execute(compiled.program, input);
}

}  // namespace minigroovy::test
