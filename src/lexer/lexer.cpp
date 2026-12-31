#include "lexer.h"
#include <cstdint>
 
bool Lexer::is_at_end() {
    return current >= source.size();
}
 
char Lexer::advance() {
    char c = source[current];
    current++;
    if(c == '\n') {
        line++;
        column = 1;
    } else {
        column++;
    }
    return c;
}
 
char Lexer::peek() {
    if(is_at_end()) return '\0';
    return source[current];
}
 
char Lexer::peek_next() {
    if (current + 1 >= source.size()) return '\0';
    return source[current + 1];
}
 
bool Lexer::match(char expected) {
    if (is_at_end()) return false;
    if (source[current] != expected) return false;
    current++;
    return true;
}
void Lexer::add_token(Token::Type type) {
    std::string lexeme = source.substr(start, current - start);
    tokens.push_back(Token{type, lexeme, static_cast<u_int32_t>(line)});
}
 
void Lexer::scan_token() {
    char c = advance();
 
    switch (c) {
        // whitespace — skip, emit nothing
        case ' ':
        case '\r':
        case '\t':
        case '\n':
            break;
 
        // unambiguous single-character tokens
        case '(': add_token(Token::Type::LEFT_PAREN); break;
        case ')': add_token(Token::Type::RIGHT_PAREN); break;
        case '{': add_token(Token::Type::LEFT_CURLY); break;
        case '}': add_token(Token::Type::RIGHT_CURLY); break;
        case '[': add_token(Token::Type::LEFT_BRACKET); break;
        case ']': add_token(Token::Type::RIGHT_BRACKET); break;
        case ',': add_token(Token::Type::COMMA); break;
        case ';': add_token(Token::Type::SEMICOLON); break;
        case '.': add_token(Token::Type::DOT); break;
        case ':': add_token(Token::Type::COLON); break;
        case '%': add_token(Token::Type::PERCENT); break;
        case '^': add_token(Token::Type::CARET); break;
        case '~': add_token(Token::Type::TILDE); break;
 
        // two-character lookahead cases
        case '=':
            add_token(match('=') ? Token::Type::EQUAL_EQUAL : Token::Type::EQUAL);
            break;
        
        case '+':
            if (match('+')) add_token(Token::Type::PLUS_PLUS);
            else if (match('=')) add_token(Token::Type::PLUS_EQUAL);
            else add_token(Token::Type::PLUS);
            break;
        case '-':
            if (match('-')) add_token(Token::Type::MINUS_MINUS);
            else if (match('=')) add_token(Token::Type::MINUS_EQUAL);
            else add_token(Token::Type::MINUS);
            break;
        case '*':
            add_token(match('=') ? Token::Type::ASTERISK_EQUAL : Token::Type::ASTERISK);
            break;
        case '!':
            add_token(match('=') ? Token::Type::NOT_EQUAL : Token::Type::NOT);
            break;
        case '&':
            add_token(match('&') ? Token::Type::DOUBLE_AMPERSAND : Token::Type::AMPERSAND);
            break;
        case '|':
            add_token(match('|') ? Token::Type::DOUBLE_PIPE : Token::Type::PIPE);
            break;
        
 
        // comment vs division vs /=
        case '/':
            if (match('/')) {
                while (peek() != '\n' && !is_at_end()) advance(); // consume to end of line
            } else if (match('=')) {
                add_token(Token::Type::SLASH_EQUAL);
            } else {
                add_token(Token::Type::SLASH);
            }
            break;
 
        case '<':
            if (match('<')) {
                add_token(Token::Type::DOUBLE_LESS);
            } else if(match('=')){
                add_token(Token::Type::LESS_EQUAL);
            }else {
                add_token(Token::Type::LESS);
            }
            break;
        case '>':
            if (match('>')) {
                add_token(Token::Type::DOUBLE_GREATER);
            } else if(match('=')){
                add_token(Token::Type::GREATER_EQUAL);
            }else {
                add_token(Token::Type::GREATER);
            }
            break;
 
        case '#':
            add_token(Token::Type::HASH);
            break;
 
        default:
            if (isdigit(c)) {
                number();
            } else if (c == '"') {
                string();
            }else if (c == *"'") {
                character();
            }else if (isalpha(c) || c == '_') {
                identifier();
            } else {
                error_token(std::string("Unexpected character: '") + c + "'");
            }
            break;
    }
}
 
void Lexer::number() {
    // the first '0' was already consumed by scan_token() before calling number()
    if (peek() == 'x' || peek() == 'X') {
        advance(); // consume 'x'
        while (isxdigit(peek())) advance();
        add_token(Token::Type::INTEGER);
        return;
    }
    if (peek() == 'b' || peek() == 'B') {
        advance(); // consume 'b'
        while (peek() == '0' || peek() == '1') advance();
        add_token(Token::Type::INTEGER);
        return;
    }
 
    while (isdigit(peek())) advance();
 
    bool is_float = false;
    if (peek() == '.' && isdigit(peek_next())) {
        is_float = true;
        advance();
        while (isdigit(peek())) advance();
    }
    add_token(is_float ? Token::Type::FLOAT : Token::Type::INTEGER);
}
void Lexer::character() {
    while (peek() != *"'" && !is_at_end()) {
        advance();
    }
    advance();
    add_token(Token::Type::CHAR);
}
void Lexer::string() {
    while (peek() != '"' && !is_at_end()) {
        if (advance() == '\\' && !is_at_end()) advance();   // keep \" and \\ inside the string
    }
 
    if (is_at_end()) {
        error_token("Unterminated string.");
        return;
    }
 
    advance(); // consume the closing "
    add_token(Token::Type::STRING);
}
 
void Lexer::identifier() {
    while(isalnum(peek()) || peek() == '_') advance();
    std::string text = source.substr(start, current - start);
    Token::Type type = keyword_type(text);
    add_token(type);
}
 
Token::Type Lexer::keyword_type(const std::string& text) {
     static const std::unordered_map<std::string, Token::Type> keywords = {
         {"return",        Token::Type::RETURN},
         {"call",        Token::Type::CALL},
         {"dec",        Token::Type::FUNC_DEC},
         {"outl",        Token::Type::FUNC_OUTL},
         {"inl",        Token::Type::FUNC_INL},
         {"section",        Token::Type::KW_SECTION},
         
         {"sizeof",        Token::Type::KW_SIZEOF},
         
         {"if",        Token::Type::KW_IF},
         {"else",        Token::Type::KW_ELSE},
         {"for",        Token::Type::KW_FOR},
         {"while",        Token::Type::KW_WHILE},
         {"switch",        Token::Type::KW_SWITCH},
         {"do",        Token::Type::KW_DO},
         {"break",        Token::Type::KW_BREAK},
         {"case",        Token::Type::KW_CASE},
         {"default",        Token::Type::KW_DEFAULT},
         {"continue",        Token::Type::KW_CONTINUE},
         {"class",        Token::Type::KW_CLASS},
         {"struct",        Token::Type::KW_STRUCT},
         {"public",        Token::Type::KW_PUBLIC},
         {"private",        Token::Type::KW_PRIVATE},
         {"end",        Token::Type::KW_END},
         {"_start",        Token::Type::ENTRY},
     };
 
     auto it = keywords.find(text);
     if (it != keywords.end()) return it->second;
     return Token::Type::IDENTIFIER;
 }
 
Token Lexer::error_token(std::string message) {
    Token tok(Token::Type::TOK_ERROR, message, static_cast<u_int32_t>(line));
    tokens.push_back(tok);
    return tok;
}
 
std::vector<Token> Lexer::tokenize() {
    while (!is_at_end()) {
        start = current;
        scan_token();
    }
    tokens.push_back(Token{Token::Type::TOK_EOF, "", static_cast<u_int32_t>(line)});
    return tokens;
}
 
Lexer::Lexer(std::string source) : source(std::move(source)) {}