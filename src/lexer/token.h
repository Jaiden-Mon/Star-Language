#pragma once
#include <string>
#include <cstdint>
 
class Token {
    public:
    enum class Type {
        KW_SECTION,
        SECTION_NAME,       //like .data or .text
        DIRECTIVE,
        INTEGER,
        FLOAT,
        STRING,
        CHAR,
        LEFT_PAREN,
        RIGHT_PAREN,
        LEFT_BRACKET,
        RIGHT_BRACKET,
        LEFT_CURLY,
        RIGHT_CURLY,
        DOT,
        COMMA,
        COLON,
        SEMICOLON,
        PLUS,
        MINUS,
        GREATER,
        DOUBLE_GREATER,
        LESS,
        DOUBLE_LESS,
        LESS_EQUAL,
        GREATER_EQUAL,
        EQUAL,
        EQUAL_EQUAL,
        PLUS_EQUAL,
        MINUS_EQUAL,
        ASTERISK_EQUAL,
        SLASH_EQUAL,
        PLUS_PLUS,
        MINUS_MINUS,
        NOT_EQUAL,
        NOT,
        ASTERISK,
        SLASH,
        PERCENT,
        AMPERSAND,
        DOUBLE_AMPERSAND,
        PIPE,
        DOUBLE_PIPE,
        IDENTIFIER,     //includes the priv, kernel, dec_skip... along the other "pseudo-compiler flags". aslo the variable types (to then look up)
        HASH,
        CARET,
        TILDE,
 
        TOK_EOF,
 
        FUNC_DEC,
        FUNC_INL,
        FUNC_OUTL,
        RETURN,
        CALL,
 
        KW_IF,
        KW_ELSE,
        KW_FOR,
        KW_WHILE,
        KW_SWITCH,
        KW_DO,
        KW_CASE,
        KW_DEFAULT,
        KW_BREAK,
        KW_CONTINUE,
 
        KW_SIZEOF,
 
        KW_CLASS,
        KW_STRUCT,
        KW_PUBLIC,
        KW_PRIVATE,
 
        KW_END,
 
        ENTRY,
 
        TOK_ERROR
 
    };
 
    Type type;
    std::string lexeme;  
    uint32_t line;            
 
    Token(Type type, std::string lexeme, uint32_t line)
        : type(type), lexeme(std::move(lexeme)), line(line) {}
};
 
std::string token_type_to_string(Token::Type type);
 
 

