#pragma once

#include <ostream>

#include "lexer/lexer.hpp"
#include "parser/parser.hpp"
#include "postfix/postfix.hpp"
#include "semantic/symbol_table.hpp"

namespace minigroovy {

// Таблиця розбору: номер запису, рядок, лексема, токен, код табл. 2, індекс.
void printTokenTable(std::ostream& out, const LexResult& result);

// Таблиця ідентифікаторів: індекс та ідентифікатор.
void printIdentifierTable(std::ostream& out, const LexResult& result);

// Таблиця констант: індекс, лексема, токен, значення.
void printConstantTable(std::ostream& out, const LexResult& result);

// Підсумкове повідомлення про успішність або неуспішність аналізу.
void printSummary(std::ostream& out, const LexResult& result);

// Підсумок синтаксичного аналізу: успіх або діагностика й повідомлення про аварійне завершення.
void printParseSummary(std::ostream& out, const ParseResult& result);

// Таблиця імен, побудована семантичним аналізом: оголошення в порядку появи.
void printNameTable(std::ostream& out, const SymbolTable& table);

// Підсумок семантичного аналізу: успіх або діагностика й повідомлення про аварійне завершення.
void printSemanticSummary(std::ostream& out, const ParseResult& result);

// Програма у ПОЛІЗ: для кожного модуля змінні, функції, таблиця міток і нумерований постфіксний код.
void printPostfixProgram(std::ostream& out, const PostfixProgram& program);

}  // namespace minigroovy
