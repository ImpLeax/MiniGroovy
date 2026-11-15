#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "lexer/token.hpp"
#include "postfix/postfix.hpp"
#include "semantic/symbol_table.hpp"
#include "semantic/types.hpp"

namespace minigroovy {

// Синтаксична помилка, на якій розбір аварійно завершився.
struct SyntaxError {
    int line;
    int column;
    std::string message;  // діагностичне повідомлення
};

// Семантична помилка, на якій аналіз аварійно завершився.
struct SemanticError {
    int line;
    int column;
    std::string message;
};

// Результат синтаксичного та семантичного аналізу.
struct ParseResult {
    std::optional<SyntaxError> error;            // заповнено, якщо розбір завершився аварійно
    std::optional<SemanticError> semanticError;  // заповнено, якщо семантичний аналіз знайшов помилку

    bool ok() const { return !error.has_value() && !semanticError.has_value(); }
};

// Результат розбору виразу: його тип і, якщо воно відоме під час трансляції, значення.
struct ExprInfo {
    Type type;
    std::optional<Value> value;    // літерал або константа final, ініціалізована літералом
    bool literal = false;          // сам вираз — літерал (для чисел — можливо з унарним мінусом) або E.X
    const Token* token = nullptr;  // перша лексема виразу — позиція для повідомлень
};

// Запис ПОЛІЗ для значення, відомого під час трансляції: 5 int, "a" string, номер елемента enum.
Instruction literalInstruction(const Value& value);

// Синтаксичний і семантичний аналізатор MiniGroovy методом рекурсивного спуску,
// доповнений генеруванням постфіксного коду (ПОЛІЗ) для PSM.
// Кожному нетерміналу граматики відповідає метод parseName(); методи виразів
// повертають тип виразу, методи інструкцій — ознаку «гарантує повернення».
// Розбір виконується двома проходами: перший перевіряє синтаксис і запам'ятовує
// заголовки функцій, другий виконує семантичний аналіз і генерує ПОЛІЗ.
// Аналіз зупиняється на першій помилці.
class Parser {
public:
    // tokens — таблиця розбору від лексера; trace — потік для журналу розбору (nullptr — без журналу).
    explicit Parser(const std::vector<Token>& tokens, std::ostream* trace = nullptr);

    // Розбирає всю програму.
    ParseResult run();

    // Таблиця імен, побудована під час семантичного аналізу.
    const SymbolTable& symbols() const { return symbols_; }

    // Ім'я програми — ім'я головного модуля ПОЛІЗ (модулі функцій: ім'я$функція).
    void setProgramName(std::string name) { programName_ = std::move(name); }

    // Програма у ПОЛІЗ, згенерована другим проходом (має сенс, якщо аналіз успішний).
    const PostfixProgram& program() const { return program_; }

private:
    friend class TraceScope;

    // Параметр із заголовка функції.
    struct ParamDecl {
        Type type;
        const Token* name;
    };

    // Ліва частина присвоєння: тип місця запису та ім'я.
    struct TargetInfo {
        Type type;
        const Token* name;
        bool element = false;  // елемент масиву (запис через ASTORE), інакше змінна (= assign_op)
    };

    // Стан інструкції switch для перевірки міток.
    struct SwitchContext {
        Type selector;
        std::vector<Value> labels;
        bool hasDefault = false;
        // Генерування коду: значення case та мітки їхніх секцій перевіряються після всіх секцій.
        std::string section;                                    // мітка поточної секції
        std::vector<std::pair<Instruction, std::string>> cases;  // літерал case -> мітка секції
        std::string defaultLabel;
    };

    // Конструкція, яку завершує break: цикл або switch.
    struct Breakable {
        bool isSwitch = false;
        bool hasBreak = false;
        std::string endLabel;  // мітка за конструкцією: сюди переходить break
    };

    // Стан генерування одного модуля ПОЛІЗ.
    struct ModuleState {
        PostfixModule* module = nullptr;
        int labels = 0;                         // лічильник міток m1, m2, ...
        int temps = 0;                          // лічильник тимчасових змінних switch@N
        std::unordered_set<std::string> names;  // зайняті імена змінних модуля
    };

    bool runPass(bool semantic);

    // 7.1 Синтаксичні правила високого рівня
    void parseProgram();
    void parseGlobalItem();
    void parseDeclaration();
    void parseLocalDeclaration();
    void parseVarDeclaration();
    void parseConstDeclaration();
    void parseArrayDeclaration();
    void parseEnumDeclaration();
    void parseTypeDeclaration();
    int parseArraySize();
    std::vector<ExprInfo> parseInitList(const std::string& array, const Type& element);
    std::vector<const Token*> parseEnumItems();
    std::int64_t parseRangeBound();
    Type parseType();
    void parseFunctionDecl();
    Type parseReturnType();
    std::vector<ParamDecl> parseParamList();
    ParamDecl parseParameter();

    // 7.2 Інструкції та керуючі конструкції
    bool parseStatementList();
    bool parseBlockItem();
    bool parseStatement();
    bool parseBlock(bool newScope = true);
    void parseAssignment();
    TargetInfo parseTarget();
    void parseOutput();
    bool parseIf();
    bool parseSwitch();
    bool parseSwitchSection(SwitchContext& context);
    void parseSwitchLabel(SwitchContext& context);
    void parseCaseValue(SwitchContext& context);
    bool parseWhile();
    bool parseFor();
    void parseForInit();
    void parseForVarDecl();
    void parseForUpdate();
    void parseCallStatement();
    bool parseReturn();
    void parseBreak();
    ExprInfo parseFunctionCall();
    std::vector<ExprInfo> parseArguments(const FunctionInfo* function);

    // 7.3 Вирази
    ExprInfo parseExpression();
    ExprInfo parseOrExpr();
    ExprInfo parseAndExpr();
    ExprInfo parseEqualityExpr();
    ExprInfo parseRelExpr();
    ExprInfo parseAddExpr();
    ExprInfo parseTerm();
    ExprInfo parseUnaryExpr();
    ExprInfo parsePowerExpr();
    ExprInfo parsePrimary();
    ExprInfo parseNameExpr();
    ExprInfo parseReadCall();
    ExprInfo parseConversion();

    // Читання таблиці розбору. offset — на скільки записів заглянути вперед від поточного.
    const Token* tokenAt(std::size_t offset) const;  // nullptr — записи закінчилися
    bool atEnd() const { return numRow_ >= tokens_.size(); }
    bool is(std::size_t offset, TokenType type, std::string_view lexeme = {}) const;
    bool at(TokenType type, std::string_view lexeme = {}) const { return is(0, type, lexeme); }
    bool atKeyword(std::string_view word) const { return at(TokenType::Keyword, word); }
    bool atTypeKeyword(std::size_t offset) const;
    bool startsTypedDeclaration() const;

    // Перевірити, що поточний запис — термінал з токеном type (і лексемою lexeme, якщо задано),
    // та перейти до наступного запису. Повертає прийнятий запис. Інакше — синтаксична помилка.
    const Token& parseToken(TokenType type, std::string_view lexeme = {});

    // Обробка помилок: запам'ятати діагностику й перервати розбір.
    [[noreturn]] void fail(const std::string& message);
    [[noreturn]] void failExpected(std::string_view expected);

    // Семантична помилка в позиції лексеми at. У першому проході нічого не робить:
    // тоді перевіряється лише синтаксис, а методи після неї повертають типові значення.
    void failSem(const Token& at, const std::string& message);

    void traceLine(std::string_view text);

    // Семантичні дії (semantic.cpp)
    Symbol* declare(const Token& name, SymbolKind kind, const Type& type);
    Symbol* findSymbol(const Token& name);
    Type resolveTypeName(const Token& name);
    const FunctionInfo* findFunction(const Token& name);
    const FunctionInfo* declareFunction(const Token& name, const Type& returnType,
                                        const std::vector<ParamDecl>& params);
    const FunctionInfo* makeFunction(const std::string& name, const Type& returnType,
                                     const std::vector<ParamDecl>& params);
    ExprInfo nameValue(const Token& name);
    ExprInfo elementValue(const Token& name, const ExprInfo& index);
    ExprInfo enumValue(const Token& typeName, const Token& itemName);
    ExprInfo binary(const ExprInfo& left, const Token& op, const ExprInfo& right);
    ExprInfo unary(const Token& op, const ExprInfo& operand);
    void checkAssignable(const Type& to, const ExprInfo& from, const std::string& what);
    void checkRange(const Type& to, const ExprInfo& from, const std::string& what);
    void checkCondition(const ExprInfo& condition, std::string_view construct);
    void checkIndex(const ExprInfo& index);
    void checkArguments(const FunctionInfo& function, const Token& name, const std::vector<ExprInfo>& args);
    void checkCaseLabel(SwitchContext& context, const ExprInfo& label);
    std::int64_t intLiteral(const Token& token, bool negated);
    std::int64_t knownIntConstant(const Token& name, std::string_view what);

    // Генерування ПОЛІЗ (codegen.cpp). У першому проході всі методи нічого не роблять.
    void resetCodegen();
    void beginFunctionModule(const FunctionInfo& function);
    void endFunctionModule();
    void emit(std::string lexeme, std::string token = {});
    std::string createLabel();
    void setLabel(const std::string& label);
    void emitJump(const std::string& label);
    void emitJumpIfFalse(const std::string& label);
    std::string reserveVariable(const std::string& name, const Type& type);
    std::string reserveTemp(const std::string& prefix);
    void setVariableType(const std::string& name, const Type& type);
    void emitVariable(const Symbol* symbol, const std::string& access);
    void emitDefault(const Type& type);
    void emitStore(const Type& to, const ExprInfo& from);
    void emitBinary(const Token& op, const ExprInfo& left, const ExprInfo& right, const ExprInfo& result);
    void emitNegate(const ExprInfo& operand, const ExprInfo& result);
    void emitConversion(const Type& to, const ExprInfo& argument);
    void emitCall(const FunctionInfo& function);
    void emitIntCheck();
    void emitAssign(const TargetInfo& target, const ExprInfo& value);

    const std::vector<Token>& tokens_;
    std::size_t numRow_ = 0;  // номер поточного запису таблиці розбору (з 0)
    std::optional<SyntaxError> error_;

    std::ostream* trace_ = nullptr;  // потік журналу розбору або nullptr
    int depth_ = 0;                  // глибина вкладеності викликів для відступів журналу

    // Семантичний аналіз
    bool semantic_ = false;  // другий прохід: семантичні помилки зупиняють аналіз
    std::optional<SemanticError> semError_;
    SymbolTable symbols_;
    std::unordered_map<std::string, std::size_t> functionHeaders_;  // ім'я функції -> номер запису заголовка
    std::unordered_map<std::string, const FunctionInfo*> functions_;  // уже визначені сигнатури
    const FunctionInfo* currentFunction_ = nullptr;                 // функція, тіло якої розбирається
    std::vector<Breakable> breakables_;                             // охоплювальні цикли та switch
    bool negateNext_ = false;  // перед літералом стоїть унарний мінус (для -2147483648)

    // Генерування ПОЛІЗ
    std::string programName_ = "program";
    PostfixProgram program_;
    ModuleState main_;             // головний модуль: глобальні змінні та інструкції верхнього рівня
    ModuleState function_;         // модуль функції, тіло якої розбирається
    ModuleState* gen_ = &main_;    // модуль, до якого додається код
};

}  // namespace minigroovy
