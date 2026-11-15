#include "parser/parser.hpp"

#include <format>
#include <string>
#include <utility>

namespace minigroovy {

namespace {

// Виняток, яким fail() перериває рекурсивний спуск. Діагностику на цей момент уже записано в error_.
struct SyntaxFailure {};

// Виняток, яким failSem() перериває семантичний аналіз. Діагностику записано в semError_.
struct SemanticFailure {};

constexpr int kTraceIndent = 2;  // крок відступу журналу розбору

// Назва категорії лексем для повідомлення «expected ...».
std::string_view describeTokenType(TokenType type) {
    switch (type) {
        case TokenType::Id: return "identifier";
        case TokenType::IntNum: return "integer constant";
        case TokenType::FloatNum: return "float constant";
        case TokenType::StrVal: return "string constant";
        case TokenType::BoolVal: return "boolean constant";
        default: return tokenTypeName(type);
    }
}

BaseType typeKeyword(std::string_view word) {
    if (word == "int") return BaseType::Int;
    if (word == "float") return BaseType::Float;
    if (word == "boolean") return BaseType::Boolean;
    return BaseType::String;
}

}  // namespace

// Рядок журналу «parseName():» на вході в метод розбору та збільшення відступу;
// відступ зменшується автоматично на виході з методу, зокрема під час аварійного завершення.
class TraceScope {
public:
    TraceScope(Parser& parser, std::string_view name) : parser_(parser) {
        if (parser_.trace_) parser_.traceLine(std::string(name) + "():");
        ++parser_.depth_;
    }
    ~TraceScope() { --parser_.depth_; }

    TraceScope(const TraceScope&) = delete;
    TraceScope& operator=(const TraceScope&) = delete;

private:
    Parser& parser_;
};

Parser::Parser(const std::vector<Token>& tokens, std::ostream* trace) : tokens_(tokens), trace_(trace) {}

ParseResult Parser::run() {
    ParseResult result;
    // Прохід 1: синтаксичний аналіз (як у КП2) і пошук заголовків функцій.
    functionHeaders_.clear();
    if (!runPass(false)) {
        result.error = error_;
        return result;
    }
    // Прохід 2: семантичний аналіз і генерування ПОЛІЗ. Синтаксис уже перевірено, журнал не потрібен.
    std::ostream* trace = std::exchange(trace_, nullptr);
    runPass(true);
    trace_ = trace;
    result.semanticError = semError_;
    return result;
}

bool Parser::runPass(bool semantic) {
    semantic_ = semantic;
    numRow_ = 0;
    depth_ = 0;
    error_.reset();
    semError_.reset();
    symbols_.reset();
    functions_.clear();
    currentFunction_ = nullptr;
    breakables_.clear();
    negateNext_ = false;
    resetCodegen();
    try {
        parseProgram();
    } catch (const SyntaxFailure&) {
        // Діагностику записано в error_ функцією fail().
        return false;
    } catch (const SemanticFailure&) {
        // Діагностику записано в semError_ функцією failSem().
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Читання таблиці розбору
// ---------------------------------------------------------------------------

const Token* Parser::tokenAt(std::size_t offset) const {
    const std::size_t row = numRow_ + offset;
    return row < tokens_.size() ? &tokens_[row] : nullptr;
}

bool Parser::is(std::size_t offset, TokenType type, std::string_view lexeme) const {
    const Token* token = tokenAt(offset);
    return token != nullptr && token->type == type && (lexeme.empty() || token->lexeme == lexeme);
}

bool Parser::atTypeKeyword(std::size_t offset) const {
    return is(offset, TokenType::Keyword, "int") || is(offset, TokenType::Keyword, "float") ||
           is(offset, TokenType::Keyword, "boolean") || is(offset, TokenType::Keyword, "String");
}

// Чи починається з поточного запису оголошення з типом: Type Ident ...
// Type = 'int' | 'float' | 'boolean' | 'String' | TypeName, де TypeName = Ident.
// Оголошення з TypeName і присвоєння/виклик починаються однаково — з Ident,
// тому заглядаємо на запис уперед: «Ident Ident» може бути лише оголошенням.
bool Parser::startsTypedDeclaration() const {
    return atTypeKeyword(0) || (at(TokenType::Id) && is(1, TokenType::Id));
}

const Token& Parser::parseToken(TokenType type, std::string_view lexeme) {
    std::string expected;
    if (lexeme.empty()) {
        expected = describeTokenType(type);
    } else {
        expected = std::format("'{}'", lexeme);
    }
    if (atEnd()) failExpected(expected);

    const Token& token = tokens_[numRow_];
    if (token.type != type || (!lexeme.empty() && token.lexeme != lexeme)) failExpected(expected);

    if (trace_) {
        traceLine(std::format("parseToken: line {}, token ('{}', {})", token.line, token.lexeme,
                              tokenTypeName(token.type)));
    }
    ++numRow_;
    return token;
}

// ---------------------------------------------------------------------------
// Обробка помилок і журнал
// ---------------------------------------------------------------------------

void Parser::fail(const std::string& message) {
    if (const Token* token = tokenAt(0)) {
        error_ = SyntaxError{token->line, token->column, message};
    } else if (!tokens_.empty()) {
        // Записи закінчилися: помилка — одразу за останньою лексемою програми.
        const Token& last = tokens_.back();
        error_ = SyntaxError{last.line, last.column + static_cast<int>(last.lexeme.size()), message};
    } else {
        error_ = SyntaxError{1, 1, message};
    }
    throw SyntaxFailure{};
}

void Parser::failExpected(std::string_view expected) {
    if (const Token* token = tokenAt(0)) {
        fail(std::format("expected {} but found '{}' ({})", expected, token->lexeme, tokenTypeName(token->type)));
    }
    fail(std::format("unexpected end of program, expected {}", expected));
}

void Parser::failSem(const Token& at, const std::string& message) {
    if (!semantic_) return;
    semError_ = SemanticError{at.line, at.column, message};
    throw SemanticFailure{};
}

void Parser::traceLine(std::string_view text) {
    *trace_ << std::string(static_cast<std::size_t>(depth_ * kTraceIndent), ' ') << text << '\n';
}

// ---------------------------------------------------------------------------
// 7.1 Синтаксичні правила високого рівня
// ---------------------------------------------------------------------------

// Program = { GlobalItem } .
void Parser::parseProgram() {
    TraceScope scope(*this, "parseProgram");
    while (!atEnd()){
        parseGlobalItem();
    }
}

// GlobalItem = Declaration | FunctionDecl | Statement .
void Parser::parseGlobalItem() {
    TraceScope scope(*this, "parseGlobalItem");
    if (atKeyword("void")) {
        parseFunctionDecl();
    } else if (atKeyword("final") || atKeyword("enum") || atKeyword("type")) {
        parseDeclaration();
    } else if (startsTypedDeclaration()) {
        // Type Ident '(' — функція, інакше — оголошення змінної чи масиву.
        if (is(2, TokenType::Paren, "(")) {
            parseFunctionDecl();
        } else {
            parseDeclaration();
        }
    } else {
        parseStatement();
    }
}

// Declaration = VarDeclaration | ConstDeclaration | ArrayDeclaration
//             | EnumDeclaration | TypeDeclaration .
void Parser::parseDeclaration() {
    TraceScope scope(*this, "parseDeclaration");
    if (atKeyword("enum")) {
        parseEnumDeclaration();
    } else if (atKeyword("type")) {
        parseTypeDeclaration();
    } else {
        parseLocalDeclaration();
    }
}

// LocalDeclaration = VarDeclaration | ConstDeclaration | ArrayDeclaration .
// VarDeclaration і ArrayDeclaration мають спільний початок Type Ident,
// їх розрізняє третій запис: '[' — масив.
void Parser::parseLocalDeclaration() {
    TraceScope scope(*this, "parseLocalDeclaration");
    if (atKeyword("final")) {
        parseConstDeclaration();
    } else if (is(2, TokenType::Bracket, "[")) {
        parseArrayDeclaration();
    } else {
        parseVarDeclaration();
    }
}

// VarDeclaration = Type Ident [ '=' Expression ] ';' .
// Ім'я оголошується після ініціалізатора: звертатися до змінної у власному
// ініціалізаторі не можна.
// ПОЛІЗ: x ПОЛІЗ(Expression) = (без ініціалізатора — значення за замовчуванням).
void Parser::parseVarDeclaration() {
    TraceScope scope(*this, "parseVarDeclaration");
    const Type type = parseType();
    const Token& name = parseToken(TokenType::Id);
    const std::string target = reserveVariable(name.lexeme, type);
    emit(target, "l-val");
    if (at(TokenType::AssignOp)) {
        parseToken(TokenType::AssignOp, "=");
        const ExprInfo init = parseExpression();
        checkAssignable(type, init, std::format("initialization of '{}'", name.lexeme));
        emitStore(type, init);
    } else {
        emitDefault(type);
    }
    emit("=", "assign_op");
    parseToken(TokenType::Punct, ";");
    if (Symbol* symbol = declare(name, SymbolKind::Variable, type)) symbol->target = target;
}

// ConstDeclaration = 'final' Type Ident '=' Expression ';' .
// Значення константи відоме під час трансляції лише тоді, коли ініціалізатор — літерал.
void Parser::parseConstDeclaration() {
    TraceScope scope(*this, "parseConstDeclaration");
    parseToken(TokenType::Keyword, "final");
    const Type type = parseType();
    const Token& name = parseToken(TokenType::Id);
    const std::string target = reserveVariable(name.lexeme, type);
    emit(target, "l-val");
    parseToken(TokenType::AssignOp, "=");
    const ExprInfo init = parseExpression();
    parseToken(TokenType::Punct, ";");
    checkAssignable(type, init, std::format("initialization of '{}'", name.lexeme));
    emitStore(type, init);
    emit("=", "assign_op");

    Symbol* symbol = declare(name, SymbolKind::Constant, type);
    if (symbol != nullptr) symbol->target = target;
    if (symbol != nullptr && init.literal) {
        symbol->value = init.value;
        // Ціле значення константи типу float зберігаємо як дійсне.
        if (const auto* i = std::get_if<std::int64_t>(&*init.value); i != nullptr && type.base == BaseType::Float) {
            symbol->value = static_cast<double>(*i);
        }
    }
}

// ArrayDeclaration = Type Ident '[' ArraySize ']' [ '=' '{' InitList '}' ] ';' .
// ПОЛІЗ: a ANEW (новий масив зі значеннями за замовчуванням), далі для кожного
// ініціалізатора a i ПОЛІЗ(Expression) ASTORE.
void Parser::parseArrayDeclaration() {
    TraceScope scope(*this, "parseArrayDeclaration");
    const Type type = parseType();
    const Token& name = parseToken(TokenType::Id);
    parseToken(TokenType::Bracket, "[");
    const int length = parseArraySize();
    parseToken(TokenType::Bracket, "]");
    Type arrayType = type;
    arrayType.array = true;
    arrayType.length = length;
    const std::string target = reserveVariable(name.lexeme, arrayType);
    emit(target, "l-val");
    emit("ANEW", "arr_op");
    if (at(TokenType::AssignOp)) {
        parseToken(TokenType::AssignOp, "=");
        parseToken(TokenType::Brace, "{");
        const std::vector<ExprInfo> values = parseInitList(target, type);
        parseToken(TokenType::Brace, "}");
        if (static_cast<int>(values.size()) != length) {
            failSem(name, std::format("array '{}' has {} elements but {} initializers are given", name.lexeme,
                                      length, values.size()));
        }
        for (std::size_t i = 0; i < values.size(); ++i) {
            checkAssignable(type, values[i], std::format("element {} of array '{}'", i, name.lexeme));
        }
    }
    parseToken(TokenType::Punct, ";");
    if (Symbol* symbol = declare(name, SymbolKind::Array, arrayType)) symbol->target = target;
}

// EnumDeclaration = 'enum' Ident '{' EnumItems '}' .
void Parser::parseEnumDeclaration() {
    TraceScope scope(*this, "parseEnumDeclaration");
    parseToken(TokenType::Keyword, "enum");
    const Token& name = parseToken(TokenType::Id);
    parseToken(TokenType::Brace, "{");
    const std::vector<const Token*> items = parseEnumItems();
    parseToken(TokenType::Brace, "}");

    UserType type{name.lexeme, BaseType::Enum, {}};
    for (const Token* item : items) {
        for (const std::string& previous : type.items) {
            if (previous == item->lexeme) failSem(*item, std::format("duplicate enum item '{}'", item->lexeme));
        }
        type.items.push_back(item->lexeme);
    }
    const UserType& stored = symbols_.addUserType(std::move(type));
    if (Symbol* symbol = declare(name, SymbolKind::Enum, Type{BaseType::Enum, &stored})) symbol->userType = &stored;
}

// TypeDeclaration = 'type' Ident '=' RangeBound '..' RangeBound ';' .
void Parser::parseTypeDeclaration() {
    TraceScope scope(*this, "parseTypeDeclaration");
    parseToken(TokenType::Keyword, "type");
    const Token& name = parseToken(TokenType::Id);
    parseToken(TokenType::AssignOp, "=");
    const std::int64_t low = parseRangeBound();
    parseToken(TokenType::RangeOp, "..");
    const std::int64_t high = parseRangeBound();
    parseToken(TokenType::Punct, ";");
    if (low > high) {
        failSem(name, std::format("lower bound {} of range type '{}' is greater than upper bound {}", low,
                                  name.lexeme, high));
    }
    const UserType& stored = symbols_.addUserType(UserType{name.lexeme, BaseType::Range, {}, low, high});
    if (Symbol* symbol = declare(name, SymbolKind::Range, Type{BaseType::Range, &stored})) symbol->userType = &stored;
}

// ArraySize = IntConst | Ident .
// Довжина — додатне ціле, відоме під час трансляції.
int Parser::parseArraySize() {
    TraceScope scope(*this, "parseArraySize");
    std::int64_t size = 0;
    const Token* token = tokenAt(0);
    if (at(TokenType::IntNum)) {
        size = intLiteral(parseToken(TokenType::IntNum), false);
    } else if (at(TokenType::Id)) {
        size = knownIntConstant(parseToken(TokenType::Id), "array size");
    } else {
        failExpected("array size (integer constant or identifier)");
    }
    if (size <= 0) {
        failSem(*token, std::format("array size must be a positive integer, found {}", size));
        return 1;
    }
    return static_cast<int>(size);
}

// InitList = Expression { ',' Expression } .
// Кожен вираз записується в наступний елемент масиву array.
std::vector<ExprInfo> Parser::parseInitList(const std::string& array, const Type& element) {
    TraceScope scope(*this, "parseInitList");
    std::vector<ExprInfo> values;
    const auto parseElement = [&] {
        emit(array, "r-val");
        emit(std::to_string(values.size()), "int");
        const ExprInfo value = parseExpression();
        emitStore(element, value);
        emit("ASTORE", "arr_op");
        values.push_back(value);
    };
    parseElement();
    while (at(TokenType::Punct, ",")) {
        parseToken(TokenType::Punct, ",");
        parseElement();
    }
    return values;
}

// EnumItems = Ident { ',' Ident } .
std::vector<const Token*> Parser::parseEnumItems() {
    TraceScope scope(*this, "parseEnumItems");
    std::vector<const Token*> items{&parseToken(TokenType::Id)};
    while (at(TokenType::Punct, ",")) {
        parseToken(TokenType::Punct, ",");
        items.push_back(&parseToken(TokenType::Id));
    }
    return items;
}

// RangeBound = [ '-' ] IntConst | Ident .
std::int64_t Parser::parseRangeBound() {
    TraceScope scope(*this, "parseRangeBound");
    if (at(TokenType::Id)) {
        return knownIntConstant(parseToken(TokenType::Id), "range bound");
    }
    bool negated = false;
    if (at(TokenType::AddOp, "-")) {
        parseToken(TokenType::AddOp, "-");
        negated = true;
    }
    if (!at(TokenType::IntNum)) failExpected("range bound (integer constant or identifier)");
    const std::int64_t value = intLiteral(parseToken(TokenType::IntNum), negated);
    return negated ? -value : value;
}

// Type = 'int' | 'float' | 'boolean' | 'String' | TypeName .
// TypeName = Ident .
Type Parser::parseType() {
    TraceScope scope(*this, "parseType");
    if (atTypeKeyword(0)) {
        return Type::of(typeKeyword(parseToken(TokenType::Keyword).lexeme));
    }
    if (at(TokenType::Id)) {
        return resolveTypeName(parseToken(TokenType::Id));
    }
    failExpected("type");
}

// FunctionDecl = ReturnType Ident '(' [ ParamList ] ')' Block .
// Параметри й локальні змінні верхнього рівня тіла належать одній області видимості.
void Parser::parseFunctionDecl() {
    TraceScope scope(*this, "parseFunctionDecl");
    const std::size_t header = numRow_;
    const Type returnType = parseReturnType();
    const Token& name = parseToken(TokenType::Id);
    functionHeaders_.try_emplace(name.lexeme, header);
    parseToken(TokenType::Paren, "(");
    std::vector<ParamDecl> params;
    if (!at(TokenType::Paren, ")")) params = parseParamList();
    parseToken(TokenType::Paren, ")");

    const FunctionInfo* function = declareFunction(name, returnType, params);
    symbols_.openScope();
    currentFunction_ = function;
    // Тіло функції — окремий модуль ПОЛІЗ; параметри — перші змінні його секції .vars.
    if (function != nullptr) beginFunctionModule(*function);
    for (const ParamDecl& param : params) {
        const std::string target = reserveVariable(param.name->lexeme, param.type);
        if (Symbol* symbol = declare(*param.name, SymbolKind::Parameter, param.type)) symbol->target = target;
    }

    const bool returns = parseBlock(false);
    if (returnType.base != BaseType::Void && !returns) {
        failSem(name, std::format("function '{}' does not return a value on every path", name.lexeme));
    }
    // Функція void може завершитися без return: тоді повернення — в кінці тіла
    // (якщо тіло вже не закінчується інструкцією RET).
    if (returnType.base == BaseType::Void && semantic_ &&
        (gen_->module->code.empty() || gen_->module->code.back().lexeme != "RET")) {
        emit("RET");
    }
    endFunctionModule();
    currentFunction_ = nullptr;
    symbols_.closeScope();
}

// ReturnType = Type | 'void' .
Type Parser::parseReturnType() {
    TraceScope scope(*this, "parseReturnType");
    if (atKeyword("void")) {
        parseToken(TokenType::Keyword, "void");
        return Type::of(BaseType::Void);
    }
    return parseType();
}

// ParamList = Parameter { ',' Parameter } .
std::vector<Parser::ParamDecl> Parser::parseParamList() {
    TraceScope scope(*this, "parseParamList");
    std::vector<ParamDecl> params{parseParameter()};
    while (at(TokenType::Punct, ",")) {
        parseToken(TokenType::Punct, ",");
        params.push_back(parseParameter());
    }
    return params;
}

// Parameter = Type Ident [ '[' ']' ] .
Parser::ParamDecl Parser::parseParameter() {
    TraceScope scope(*this, "parseParameter");
    ParamDecl param{parseType(), nullptr};
    param.name = &parseToken(TokenType::Id);
    if (at(TokenType::Bracket, "[")) {
        parseToken(TokenType::Bracket, "[");
        parseToken(TokenType::Bracket, "]");
        param.type.array = true;
    }
    return param;
}

// ---------------------------------------------------------------------------
// 7.2 Інструкції та керуючі конструкції
// Методи інструкцій повертають true, якщо інструкція гарантує повернення
// значення з функції (return у кожному шляху виконання).
// ---------------------------------------------------------------------------

// StatementList = { BlockItem } .
// Список закінчується перед '}' (кінець блоку), перед 'case'/'default'
// (наступна секція switch) або в кінці таблиці розбору.
// Послідовність гарантує повернення, якщо його гарантує хоча б одна інструкція.
bool Parser::parseStatementList() {
    TraceScope scope(*this, "parseStatementList");
    bool returns = false;
    while (!atEnd() && !at(TokenType::Brace, "}") && !atKeyword("case") && !atKeyword("default")) {
        if (parseBlockItem()) returns = true;
    }
    return returns;
}

// BlockItem = LocalDeclaration | Statement .
bool Parser::parseBlockItem() {
    TraceScope scope(*this, "parseBlockItem");
    // Функції, перелічення й діапазонні типи оголошуються лише на глобальному рівні.
    if (atKeyword("enum") || atKeyword("type")) {
        fail(std::format("'{}' declarations are allowed only at the global level", tokens_[numRow_].lexeme));
    }
    if (atKeyword("void") || (startsTypedDeclaration() && is(2, TokenType::Paren, "("))) {
        fail("function declarations are allowed only at the global level");
    }
    if (atKeyword("final") || startsTypedDeclaration()) {
        parseLocalDeclaration();
        return false;
    }
    return parseStatement();
}

// Statement = Assignment | Output | IfStatement | SwitchStatement | WhileStatement
//           | ForStatement | CallStatement | ReturnStatement | BreakStatement | Block .
// Альтернативу визначає поточний запис; для Ident — ще й наступний: '(' — виклик функції.
bool Parser::parseStatement() {
    TraceScope scope(*this, "parseStatement");
    if (at(TokenType::Id)) {
        if (is(1, TokenType::Paren, "(")) {
            parseCallStatement();
        } else {
            parseAssignment();
        }
    } else if (at(TokenType::Builtin, "print")) {
        parseOutput();
    } else if (atKeyword("if")) {
        return parseIf();
    } else if (atKeyword("switch")) {
        return parseSwitch();
    } else if (atKeyword("while")) {
        return parseWhile();
    } else if (atKeyword("for")) {
        return parseFor();
    } else if (atKeyword("return")) {
        return parseReturn();
    } else if (atKeyword("break")) {
        parseBreak();
    } else if (at(TokenType::Brace, "{")) {
        return parseBlock();
    } else {
        failExpected("statement");
    }
    return false;
}

// Block = '{' StatementList '}' .
// Блок — окрема область видимості; тіло функції використовує область параметрів (newScope = false).
bool Parser::parseBlock(bool newScope) {
    TraceScope scope(*this, "parseBlock");
    parseToken(TokenType::Brace, "{");
    if (newScope) symbols_.openScope();
    const bool returns = parseStatementList();
    if (newScope) symbols_.closeScope();
    parseToken(TokenType::Brace, "}");
    return returns;
}

// Assignment = Target '=' Expression ';' .
// ПОЛІЗ: x ПОЛІЗ(Expression) =   або   a ПОЛІЗ(index) ПОЛІЗ(Expression) ASTORE.
void Parser::parseAssignment() {
    TraceScope scope(*this, "parseAssignment");
    const TargetInfo target = parseTarget();
    parseToken(TokenType::AssignOp, "=");
    const ExprInfo value = parseExpression();
    parseToken(TokenType::Punct, ";");
    checkAssignable(target.type, value, std::format("assignment to '{}'", target.name->lexeme));
    emitAssign(target, value);
}

// Target = Ident [ '[' Expression ']' ] .
// Ціль — змінна, параметр або елемент масиву; константа й масив цілком — ні.
Parser::TargetInfo Parser::parseTarget() {
    TraceScope scope(*this, "parseTarget");
    const Token& name = parseToken(TokenType::Id);
    if (at(TokenType::Bracket, "[")) {
        emitVariable(symbols_.lookup(name.lexeme), "r-val");  // посилання на масив
        parseToken(TokenType::Bracket, "[");
        const ExprInfo index = parseExpression();
        parseToken(TokenType::Bracket, "]");
        return {elementValue(name, index).type, &name, true};
    }
    const Symbol* symbol = findSymbol(name);
    if (symbol == nullptr) return {Type{}, &name};
    if (symbol->kind == SymbolKind::Constant) {
        failSem(name, std::format("cannot assign to constant '{}'", name.lexeme));
    } else if (symbol->type.array) {
        failSem(name, std::format("cannot assign to array '{}' as a whole", name.lexeme));
    } else if (symbol->kind != SymbolKind::Variable && symbol->kind != SymbolKind::Parameter) {
        failSem(name, std::format("'{}' is not a variable", name.lexeme));
    }
    emitVariable(symbol, "l-val");
    return {symbol->type, &name};
}

// Output = 'print' '(' Expression ')' ';' .
// Виводяться числа, логічні значення й рядки; значення перелічень і масиви — ні.
void Parser::parseOutput() {
    TraceScope scope(*this, "parseOutput");
    parseToken(TokenType::Builtin, "print");
    parseToken(TokenType::Paren, "(");
    const ExprInfo value = parseExpression();
    parseToken(TokenType::Paren, ")");
    parseToken(TokenType::Punct, ";");
    const bool printable = !value.type.array && value.type.base != BaseType::Enum && value.type.base != BaseType::Void;
    if (!printable) failSem(*value.token, std::format("print cannot output a value of type {}", typeName(value.type)));
    emit("WRITE", "out_op");  // вивід без переведення рядка (розширення PSM)
}

// IfStatement = 'if' '(' Expression ')' Block [ 'else' Block ] .
// Гарантує повернення лише за наявності else, коли його гарантують обидва блоки.
// ПОЛІЗ: ПОЛІЗ(Expression) m1 JF ПОЛІЗ(Block1) m2 JMP m1 : ПОЛІЗ(Block2) m2 :
//        без else: ПОЛІЗ(Expression) m1 JF ПОЛІЗ(Block1) m1 :
bool Parser::parseIf() {
    TraceScope scope(*this, "parseIf");
    parseToken(TokenType::Keyword, "if");
    parseToken(TokenType::Paren, "(");
    checkCondition(parseExpression(), "if");
    parseToken(TokenType::Paren, ")");
    const std::string elseLabel = createLabel();
    emitJumpIfFalse(elseLabel);
    const bool thenReturns = parseBlock();
    if (atKeyword("else")) {
        parseToken(TokenType::Keyword, "else");
        const std::string endLabel = createLabel();
        emitJump(endLabel);
        setLabel(elseLabel);
        const bool elseReturns = parseBlock();
        setLabel(endLabel);
        return thenReturns && elseReturns;
    }
    setLabel(elseLabel);
    return false;
}

// SwitchStatement = 'switch' '(' Expression ')' '{' { SwitchSection } '}' .
// Гарантує повернення, якщо є default, немає break цього switch, а остання
// секція гарантує повернення: через провалювання кожен шлях доходить до неї.
// ПОЛІЗ: селектор зберігається в тимчасовій змінній, секції йдуть підряд (провалювання),
// а перевірки значень case — після секцій, коли всі значення вже відомі:
//   s ПОЛІЗ(Expression) =  mT JMP
//   m1 : ПОЛІЗ(секція 1)  m2 : ПОЛІЗ(секція 2) ...  mE JMP
//   mT : s v1 != m1 JF  s v2 != m2 JF ...  (mDefault | mE) JMP  mE :
bool Parser::parseSwitch() {
    TraceScope scope(*this, "parseSwitch");
    parseToken(TokenType::Keyword, "switch");
    parseToken(TokenType::Paren, "(");
    const std::string temp = reserveTemp("switch");
    emit(temp, "l-val");
    const ExprInfo selector = parseExpression();
    parseToken(TokenType::Paren, ")");
    const bool allowed = isIntegral(selector.type) ||
                         (!selector.type.array &&
                          (selector.type.base == BaseType::String || selector.type.base == BaseType::Enum));
    if (!allowed) {
        failSem(*selector.token,
                std::format("switch selector must be int, String or enum, found {}", typeName(selector.type)));
    }

    setVariableType(temp, selector.type);
    emit("=", "assign_op");
    const std::string testLabel = createLabel();
    const std::string endLabel = createLabel();
    emitJump(testLabel);

    parseToken(TokenType::Brace, "{");
    SwitchContext context;
    context.selector = selector.type;
    breakables_.push_back({true, false, endLabel});
    bool lastReturns = false;
    while (!at(TokenType::Brace, "}")) {
        if (!atKeyword("case") && !atKeyword("default")) failExpected("'case', 'default' or '}'");
        lastReturns = parseSwitchSection(context);
    }
    const bool hasBreak = breakables_.back().hasBreak;
    breakables_.pop_back();
    parseToken(TokenType::Brace, "}");

    emitJump(endLabel);
    setLabel(testLabel);
    for (const auto& [value, section] : context.cases) {
        emit(temp, "r-val");
        emit(value.lexeme, value.token);
        emit("!=", "rel_op");
        emitJumpIfFalse(section);
    }
    emitJump(context.defaultLabel.empty() ? endLabel : context.defaultLabel);
    setLabel(endLabel);
    return context.hasDefault && !hasBreak && lastReturns;
}

// SwitchSection = SwitchLabel { SwitchLabel } StatementList .
// Кожна секція — окрема область видимості.
bool Parser::parseSwitchSection(SwitchContext& context) {
    TraceScope scope(*this, "parseSwitchSection");
    context.section = createLabel();
    setLabel(context.section);
    parseSwitchLabel(context);
    while (atKeyword("case") || atKeyword("default")) parseSwitchLabel(context);
    symbols_.openScope();
    const bool returns = parseStatementList();
    symbols_.closeScope();
    return returns;
}

// SwitchLabel = 'case' CaseValue ':' | 'default' ':' .
void Parser::parseSwitchLabel(SwitchContext& context) {
    TraceScope scope(*this, "parseSwitchLabel");
    if (atKeyword("default")) {
        const Token& label = parseToken(TokenType::Keyword, "default");
        if (context.hasDefault) failSem(label, "switch has more than one default label");
        context.hasDefault = true;
        context.defaultLabel = context.section;
    } else {
        parseToken(TokenType::Keyword, "case");
        parseCaseValue(context);
    }
    parseToken(TokenType::Punct, ":");
}

// CaseValue = [ '-' ] IntConst | StringConst | Ident [ '.' Ident ] .
// Мітка — значення типу селектора, відоме під час трансляції.
void Parser::parseCaseValue(SwitchContext& context) {
    TraceScope scope(*this, "parseCaseValue");
    ExprInfo label;
    if (at(TokenType::StrVal)) {
        const Token& token = parseToken(TokenType::StrVal);
        label = {Type::of(BaseType::String), token.lexeme, true, &token};
    } else if (at(TokenType::Id)) {
        const Token& name = parseToken(TokenType::Id);
        if (at(TokenType::Punct, ".")) {
            parseToken(TokenType::Punct, ".");
            label = enumValue(name, parseToken(TokenType::Id));
        } else {
            label = nameValue(name);
            if (!label.value) {
                failSem(name, std::format("case label '{}' must be a constant known at translation time",
                                          name.lexeme));
            }
        }
    } else if (at(TokenType::AddOp, "-") || at(TokenType::IntNum)) {
        const Token* first = tokenAt(0);
        bool negated = false;
        if (at(TokenType::AddOp, "-")) {
            parseToken(TokenType::AddOp, "-");
            negated = true;
        }
        const std::int64_t value = intLiteral(parseToken(TokenType::IntNum), negated);
        label = {Type::of(BaseType::Int), negated ? -value : value, true, first};
    } else {
        failExpected("case value (integer, string or enumeration constant)");
    }
    checkCaseLabel(context, label);
    if (semantic_ && label.value) context.cases.emplace_back(literalInstruction(*label.value), context.section);
}

// WhileStatement = 'while' '(' Expression ')' Block .
// Цикли не гарантують повернення: тіло може не виконатися жодного разу.
// ПОЛІЗ: m1 : ПОЛІЗ(Expression) m2 JF ПОЛІЗ(Block) m1 JMP m2 :
bool Parser::parseWhile() {
    TraceScope scope(*this, "parseWhile");
    parseToken(TokenType::Keyword, "while");
    const std::string startLabel = createLabel();
    setLabel(startLabel);
    parseToken(TokenType::Paren, "(");
    checkCondition(parseExpression(), "while");
    parseToken(TokenType::Paren, ")");
    const std::string endLabel = createLabel();
    emitJumpIfFalse(endLabel);
    breakables_.push_back({false, false, endLabel});
    parseBlock();
    breakables_.pop_back();
    emitJump(startLabel);
    setLabel(endLabel);
    return false;
}

// ForStatement = 'for' '(' [ ForInit ] ';' [ Expression ] ';' [ ForUpdate ] ')' Block .
// Змінна з ForInit видима в умові, кроці й тілі, але не після циклу.
// ПОЛІЗ: крок записано перед тілом, а виконується після нього, тому код кроку
// обходиться переходами:
//   ПОЛІЗ(ForInit) m1 : ПОЛІЗ(Expression) m2 JF m3 JMP
//   m4 : ПОЛІЗ(ForUpdate) m1 JMP
//   m3 : ПОЛІЗ(Block) m4 JMP m2 :
bool Parser::parseFor() {
    TraceScope scope(*this, "parseFor");
    parseToken(TokenType::Keyword, "for");
    parseToken(TokenType::Paren, "(");
    symbols_.openScope();
    if (!at(TokenType::Punct, ";")) parseForInit();
    parseToken(TokenType::Punct, ";");
    const std::string conditionLabel = createLabel();
    const std::string endLabel = createLabel();
    setLabel(conditionLabel);
    if (!at(TokenType::Punct, ";")) {
        checkCondition(parseExpression(), "for");
        emitJumpIfFalse(endLabel);
    }
    parseToken(TokenType::Punct, ";");
    const std::string bodyLabel = createLabel();
    const std::string updateLabel = createLabel();
    emitJump(bodyLabel);
    setLabel(updateLabel);
    if (!at(TokenType::Paren, ")")) parseForUpdate();
    emitJump(conditionLabel);
    parseToken(TokenType::Paren, ")");
    setLabel(bodyLabel);
    breakables_.push_back({false, false, endLabel});
    parseBlock();
    breakables_.pop_back();
    emitJump(updateLabel);
    setLabel(endLabel);
    symbols_.closeScope();
    return false;
}

// ForInit = ForVarDecl | Target '=' Expression .
void Parser::parseForInit() {
    TraceScope scope(*this, "parseForInit");
    if (startsTypedDeclaration()) {
        parseForVarDecl();
    } else {
        const TargetInfo target = parseTarget();
        parseToken(TokenType::AssignOp, "=");
        const ExprInfo value = parseExpression();
        checkAssignable(target.type, value, std::format("assignment to '{}'", target.name->lexeme));
        emitAssign(target, value);
    }
}

// ForVarDecl = Type Ident [ '=' Expression ] .
void Parser::parseForVarDecl() {
    TraceScope scope(*this, "parseForVarDecl");
    const Type type = parseType();
    const Token& name = parseToken(TokenType::Id);
    const std::string target = reserveVariable(name.lexeme, type);
    emit(target, "l-val");
    if (at(TokenType::AssignOp)) {
        parseToken(TokenType::AssignOp, "=");
        const ExprInfo init = parseExpression();
        checkAssignable(type, init, std::format("initialization of '{}'", name.lexeme));
        emitStore(type, init);
    } else {
        emitDefault(type);
    }
    emit("=", "assign_op");
    if (Symbol* symbol = declare(name, SymbolKind::Variable, type)) symbol->target = target;
}

// ForUpdate = Target '=' Expression | FunctionCall .
void Parser::parseForUpdate() {
    TraceScope scope(*this, "parseForUpdate");
    if (at(TokenType::Id) && is(1, TokenType::Paren, "(")) {
        // Результат виклику не використовується — знімається зі стека.
        if (parseFunctionCall().type.base != BaseType::Void) emit("POP", "stack_op");
    } else {
        const TargetInfo target = parseTarget();
        parseToken(TokenType::AssignOp, "=");
        const ExprInfo value = parseExpression();
        checkAssignable(target.type, value, std::format("assignment to '{}'", target.name->lexeme));
        emitAssign(target, value);
    }
}

// CallStatement = FunctionCall ';' .
// Як інструкцію можна викликати будь-яку функцію; результат відкидається.
void Parser::parseCallStatement() {
    TraceScope scope(*this, "parseCallStatement");
    const ExprInfo result = parseFunctionCall();
    parseToken(TokenType::Punct, ";");
    // Результат виклику не використовується — знімається зі стека.
    if (result.type.base != BaseType::Void) emit("POP", "stack_op");
}

// ReturnStatement = 'return' [ Expression ] ';' .
bool Parser::parseReturn() {
    TraceScope scope(*this, "parseReturn");
    const Token& keyword = parseToken(TokenType::Keyword, "return");
    if (currentFunction_ == nullptr) failSem(keyword, "return outside of a function");

    if (!at(TokenType::Punct, ";")) {
        const ExprInfo value = parseExpression();
        if (currentFunction_ != nullptr) {
            if (currentFunction_->returnType.base == BaseType::Void) {
                failSem(*value.token, std::format("void function '{}' cannot return a value", currentFunction_->name));
            }
            checkAssignable(currentFunction_->returnType, value,
                            std::format("return value of '{}'", currentFunction_->name));
            emitStore(currentFunction_->returnType, value);
        }
    } else if (currentFunction_ != nullptr && currentFunction_->returnType.base != BaseType::Void) {
        failSem(keyword, std::format("function '{}' must return a value of type {}", currentFunction_->name,
                                     typeName(currentFunction_->returnType)));
    }
    parseToken(TokenType::Punct, ";");
    emit("RET");
    return true;
}

// BreakStatement = 'break' ';' .
// Завершує найближчий охоплювальний цикл або switch.
void Parser::parseBreak() {
    TraceScope scope(*this, "parseBreak");
    const Token& keyword = parseToken(TokenType::Keyword, "break");
    if (breakables_.empty()) {
        failSem(keyword, "break outside of a loop or switch");
    } else {
        breakables_.back().hasBreak = true;
        emitJump(breakables_.back().endLabel);
    }
    parseToken(TokenType::Punct, ";");
}

// FunctionCall = Ident '(' [ Arguments ] ')' .
ExprInfo Parser::parseFunctionCall() {
    TraceScope scope(*this, "parseFunctionCall");
    const Token& name = parseToken(TokenType::Id);
    const FunctionInfo* function = findFunction(name);
    parseToken(TokenType::Paren, "(");
    std::vector<ExprInfo> args;
    if (!at(TokenType::Paren, ")")) args = parseArguments(function);
    parseToken(TokenType::Paren, ")");
    if (function == nullptr) return {Type{}, {}, false, &name};
    checkArguments(*function, name, args);
    emitCall(*function);
    return {function->returnType, {}, false, &name};
}

// Arguments = Expression { ',' Expression } .
// ПОЛІЗ аргументів іде підряд; після кожного — перетворення до типу параметра.
std::vector<ExprInfo> Parser::parseArguments(const FunctionInfo* function) {
    TraceScope scope(*this, "parseArguments");
    std::vector<ExprInfo> args;
    const auto parseArgument = [&] {
        const ExprInfo arg = parseExpression();
        if (function != nullptr && args.size() < function->params.size()) {
            emitStore(function->params[args.size()].type, arg);
        }
        args.push_back(arg);
    };
    parseArgument();
    while (at(TokenType::Punct, ",")) {
        parseToken(TokenType::Punct, ",");
        parseArgument();
    }
    return args;
}

// ---------------------------------------------------------------------------
// 7.3 Вирази: кожен рівень пріоритету — окремий метод; ліва рекурсія
// замінена повторенням { ... }, тому ліва асоціативність дає цикл while.
// Кожен метод повертає тип розібраного виразу; тип результату оператора
// визначає binary() або unary().
// ---------------------------------------------------------------------------

// Expression = OrExpr .
ExprInfo Parser::parseExpression() {
    TraceScope scope(*this, "parseExpression");
    return parseOrExpr();
}

// OrExpr = AndExpr { '||' AndExpr } .
// ПОЛІЗ за короткою схемою: якщо лівий операнд true, правий не обчислюється:
//   ПОЛІЗ(a) DUP NOT m JF POP ПОЛІЗ(b) m :
ExprInfo Parser::parseOrExpr() {
    TraceScope scope(*this, "parseOrExpr");
    ExprInfo left = parseAndExpr();
    while (at(TokenType::OrOp)) {
        const Token& op = parseToken(TokenType::OrOp, "||");
        const std::string endLabel = createLabel();
        emit("DUP", "stack_op");
        emit("NOT", "bool_op");
        emitJumpIfFalse(endLabel);
        emit("POP", "stack_op");
        left = binary(left, op, parseAndExpr());
        setLabel(endLabel);
    }
    return left;
}

// AndExpr = EqualityExpr { '&&' EqualityExpr } .
// ПОЛІЗ за короткою схемою: якщо лівий операнд false, правий не обчислюється:
//   ПОЛІЗ(a) DUP m JF POP ПОЛІЗ(b) m :
ExprInfo Parser::parseAndExpr() {
    TraceScope scope(*this, "parseAndExpr");
    ExprInfo left = parseEqualityExpr();
    while (at(TokenType::AndOp)) {
        const Token& op = parseToken(TokenType::AndOp, "&&");
        const std::string endLabel = createLabel();
        emit("DUP", "stack_op");
        emitJumpIfFalse(endLabel);
        emit("POP", "stack_op");
        left = binary(left, op, parseEqualityExpr());
        setLabel(endLabel);
    }
    return left;
}

// EqualityExpr = RelExpr [ EqualityOp RelExpr ] .
// Оператор необов'язковий і не повторюється: a == b == c — синтаксична помилка.
ExprInfo Parser::parseEqualityExpr() {
    TraceScope scope(*this, "parseEqualityExpr");
    ExprInfo left = parseRelExpr();
    if (at(TokenType::RelOp, "==") || at(TokenType::RelOp, "!=")) {
        const Token& op = parseToken(TokenType::RelOp);
        const ExprInfo right = parseRelExpr();
        const ExprInfo result = binary(left, op, right);
        emitBinary(op, left, right, result);
        left = result;
        if (at(TokenType::RelOp, "==") || at(TokenType::RelOp, "!=")) {
            fail("equality operators are non-associative, use parentheses");
        }
    }
    return left;
}

// RelExpr = AddExpr [ RelOp AddExpr ] .
// Так само неасоціативний: a < b < c — синтаксична помилка.
ExprInfo Parser::parseRelExpr() {
    TraceScope scope(*this, "parseRelExpr");
    const auto atRelOp = [this] {
        return at(TokenType::RelOp, "<") || at(TokenType::RelOp, "<=") || at(TokenType::RelOp, ">") ||
               at(TokenType::RelOp, ">=");
    };
    ExprInfo left = parseAddExpr();
    if (atRelOp()) {
        const Token& op = parseToken(TokenType::RelOp);
        const ExprInfo right = parseAddExpr();
        const ExprInfo result = binary(left, op, right);
        emitBinary(op, left, right, result);
        left = result;
        if (atRelOp()) fail("relational operators are non-associative, use parentheses");
    }
    return left;
}

// AddExpr = Term { ( '+' | '-' ) Term } .
// Тип лівого операнда наступного оператора — тип уже обчисленої частини виразу.
// ПОЛІЗ: оператор додається після ПОЛІЗ обох доданків.
ExprInfo Parser::parseAddExpr() {
    TraceScope scope(*this, "parseAddExpr");
    ExprInfo left = parseTerm();
    while (at(TokenType::AddOp)) {
        const Token& op = parseToken(TokenType::AddOp);
        const ExprInfo right = parseTerm();
        const ExprInfo result = binary(left, op, right);
        emitBinary(op, left, right, result);
        left = result;
    }
    return left;
}

// Term = UnaryExpr { ( '*' | '/' ) UnaryExpr } .
ExprInfo Parser::parseTerm() {
    TraceScope scope(*this, "parseTerm");
    ExprInfo left = parseUnaryExpr();
    while (at(TokenType::MultOp)) {
        const Token& op = parseToken(TokenType::MultOp);
        const ExprInfo right = parseUnaryExpr();
        const ExprInfo result = binary(left, op, right);
        emitBinary(op, left, right, result);
        left = result;
    }
    return left;
}

// UnaryExpr = '-' UnaryExpr | '!' UnaryExpr | PowerExpr .
ExprInfo Parser::parseUnaryExpr() {
    TraceScope scope(*this, "parseUnaryExpr");
    if (at(TokenType::AddOp, "-")) {
        const Token& op = parseToken(TokenType::AddOp, "-");
        negateNext_ = true;  // дозволяє літерал 2147483648 одразу після мінуса
        const ExprInfo operand = parseUnaryExpr();
        const ExprInfo result = unary(op, operand);
        emitNegate(operand, result);
        return result;
    }
    if (at(TokenType::NotOp)) {
        const Token& op = parseToken(TokenType::NotOp, "!");
        const ExprInfo result = unary(op, parseUnaryExpr());
        emit("NOT", "bool_op");
        return result;
    }
    return parsePowerExpr();
}

// PowerExpr = Primary [ '**' UnaryExpr ] .
// Правий операнд — знову UnaryExpr (а через нього PowerExpr), тому
// 2 ** 3 ** 2 розбирається як 2 ** (3 ** 2): права асоціативність.
ExprInfo Parser::parsePowerExpr() {
    TraceScope scope(*this, "parsePowerExpr");
    ExprInfo base = parsePrimary();
    if (at(TokenType::PowOp)) {
        const Token& op = parseToken(TokenType::PowOp, "**");
        const ExprInfo exponent = parseUnaryExpr();
        const ExprInfo result = binary(base, op, exponent);
        emitBinary(op, base, exponent, result);
        base = result;
    }
    return base;
}

// Primary = Const | NameExpr | ReadCall | Conversion | '(' Expression ')' .
// Const = IntConst | FloatConst | BoolConst | StringConst .
ExprInfo Parser::parsePrimary() {
    TraceScope scope(*this, "parsePrimary");
    const bool negated = std::exchange(negateNext_, false);
    // ПОЛІЗ константи — сама константа з її типом PSM.
    if (at(TokenType::IntNum)) {
        const Token& token = parseToken(TokenType::IntNum);
        emit(token.lexeme, "int");
        return {Type::of(BaseType::Int), intLiteral(token, negated), true, &token};
    }
    if (at(TokenType::FloatNum)) {
        const Token& token = parseToken(TokenType::FloatNum);
        emit(token.lexeme, "float");
        return {Type::of(BaseType::Float), std::stod(token.lexeme), true, &token};
    }
    if (at(TokenType::StrVal)) {
        const Token& token = parseToken(TokenType::StrVal);
        emit(token.lexeme, "string");
        return {Type::of(BaseType::String), token.lexeme, true, &token};
    }
    if (at(TokenType::BoolVal)) {
        const Token& token = parseToken(TokenType::BoolVal);
        emit(token.lexeme, "bool");
        return {Type::of(BaseType::Boolean), token.lexeme == "true", true, &token};
    }
    if (at(TokenType::Id)) return parseNameExpr();
    if (at(TokenType::Builtin, "read")) return parseReadCall();
    if (atKeyword("int") || atKeyword("float")) return parseConversion();
    if (at(TokenType::Paren, "(")) {
        const Token& paren = parseToken(TokenType::Paren, "(");
        ExprInfo inner = parseExpression();
        parseToken(TokenType::Paren, ")");
        inner.token = &paren;
        return inner;
    }
    failExpected("expression");
}

// NameExpr = Ident [ '[' Expression ']' | '.' Ident | '(' [ Arguments ] ')' ] .
// Змінна, константа, елемент масиву, значення перелічення або виклик функції.
ExprInfo Parser::parseNameExpr() {
    TraceScope scope(*this, "parseNameExpr");
    const Token& name = parseToken(TokenType::Id);
    if (at(TokenType::Bracket, "[")) {
        // ПОЛІЗ: a ПОЛІЗ(index) ALOAD
        emitVariable(symbols_.lookup(name.lexeme), "r-val");
        parseToken(TokenType::Bracket, "[");
        const ExprInfo index = parseExpression();
        parseToken(TokenType::Bracket, "]");
        const ExprInfo element = elementValue(name, index);
        emit("ALOAD", "arr_op");
        return element;
    }
    if (at(TokenType::Punct, ".")) {
        // Значення перелічення під час виконання — номер елемента.
        parseToken(TokenType::Punct, ".");
        const ExprInfo item = enumValue(name, parseToken(TokenType::Id));
        if (item.value) emit(std::to_string(std::get<EnumItem>(*item.value).index), "int");
        return item;
    }
    if (at(TokenType::Paren, "(")) {
        // ПОЛІЗ: ПОЛІЗ(аргумент 1) ... ПОЛІЗ(аргумент n) f CALL
        const FunctionInfo* function = findFunction(name);
        parseToken(TokenType::Paren, "(");
        std::vector<ExprInfo> args;
        if (!at(TokenType::Paren, ")")) args = parseArguments(function);
        parseToken(TokenType::Paren, ")");
        if (function == nullptr) return {Type{}, {}, false, &name};
        checkArguments(*function, name, args);
        if (function->returnType.base == BaseType::Void) {
            failSem(name, std::format("void function '{}' cannot be used in an expression", name.lexeme));
        }
        emitCall(*function);
        return {function->returnType, {}, false, &name};
    }
    const ExprInfo value = nameValue(name);
    emitVariable(symbols_.lookup(name.lexeme), "r-val");
    return value;
}

// ReadCall = 'read' '(' ')' .
// read() повертає введений рядок.
ExprInfo Parser::parseReadCall() {
    TraceScope scope(*this, "parseReadCall");
    const Token& name = parseToken(TokenType::Builtin, "read");
    parseToken(TokenType::Paren, "(");
    parseToken(TokenType::Paren, ")");
    emit("INP", "inp_op");
    return {Type::of(BaseType::String), {}, false, &name};
}

// Conversion = ( 'int' | 'float' ) '(' Expression ')' .
// Аргумент — число або рядок.
ExprInfo Parser::parseConversion() {
    TraceScope scope(*this, "parseConversion");
    const Token& keyword = parseToken(TokenType::Keyword);
    parseToken(TokenType::Paren, "(");
    const ExprInfo argument = parseExpression();
    parseToken(TokenType::Paren, ")");
    const Type result = Type::of(typeKeyword(keyword.lexeme));
    const bool convertible =
        isNumeric(argument.type) || (!argument.type.array && argument.type.base == BaseType::String);
    if (!convertible) {
        failSem(*argument.token,
                std::format("cannot convert {} to {}", typeName(argument.type), typeName(result)));
    }
    emitConversion(result, argument);
    return {result, {}, false, &keyword};
}

}  // namespace minigroovy
