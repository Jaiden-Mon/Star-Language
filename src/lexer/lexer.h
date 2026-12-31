#pragma once
 
#include <string>
#include <vector>
#include "token.h"
#include <unordered_map>
 
 
 
class Lexer {
    public:
    Lexer(std::string source);
    std::vector<Token> tokenize();
 
    private:
    std::vector<Token> tokens;
    std::string source;
    size_t start = 0;
    size_t current = 0;
    int line = 1;
    int column = 1;
 
    bool is_at_end();
    char advance();
    char peek();
    char peek_next();
    bool match(char expected);
 
    void scan_token();
    void add_token(Token::Type type);
    
    void number();
    void string();
    void character();
    void identifier();
    Token error_token(std::string message);
 
    Token::Type keyword_type(const std::string& text);
    
    
 
};
 
 
 
 

