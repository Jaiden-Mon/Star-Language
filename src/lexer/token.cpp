#include "token.h"
 
std::string token_type_to_string(Token::Type type) {
    switch (type) {
        case Token::Type::KW_SECTION:       return "KW_SECTION";
        case Token::Type::SECTION_NAME:     return "SECTION_NAME";
        case Token::Type::DIRECTIVE:        return "DIRECTIVE";
        case Token::Type::INTEGER:          return "INTEGER";
        case Token::Type::FLOAT:            return "FLOAT";
        case Token::Type::STRING:           return "STRING";
        case Token::Type::CHAR:             return "CHAR";
        case Token::Type::LEFT_PAREN:       return "LEFT_PAREN";
        case Token::Type::RIGHT_PAREN:      return "RIGHT_PAREN";
        case Token::Type::LEFT_BRACKET:     return "LEFT_BRACKET";
        case Token::Type::RIGHT_BRACKET:    return "RIGHT_BRACKET";
        case Token::Type::LEFT_CURLY:       return "LEFT_CURLY";
        case Token::Type::RIGHT_CURLY:      return "RIGHT_CURLY";
        case Token::Type::DOT:              return "DOT";
        case Token::Type::COMMA:            return "COMMA";
        case Token::Type::COLON:            return "COLON";
        case Token::Type::SEMICOLON:        return "SEMICOLON";
        case Token::Type::PLUS:             return "PLUS";
        case Token::Type::MINUS:            return "MINUS";
        case Token::Type::GREATER:          return "GREATER";
        case Token::Type::LESS:             return "LESS";
        case Token::Type::LESS_EQUAL:       return "LESS_EQUAL";
        case Token::Type::GREATER_EQUAL:    return "GREATER_EQUAL";
        case Token::Type::EQUAL:            return "EQUAL";
        case Token::Type::EQUAL_EQUAL:      return "EQUAL_EQUAL";
        case Token::Type::PLUS_EQUAL:       return "PLUS_EQUAL";
        case Token::Type::MINUS_EQUAL:      return "MINUS_EQUAL";
        case Token::Type::ASTERISK_EQUAL:   return "ASTERISK_EQUAL";
        case Token::Type::SLASH_EQUAL:      return "SLASH_EQUAL";
        case Token::Type::PLUS_PLUS:        return "PLUS_PLUS";
        case Token::Type::MINUS_MINUS:      return "MINUS_MINUS";
        case Token::Type::NOT_EQUAL:        return "NOT_EQUAL";
        case Token::Type::NOT:              return "NOT";
        case Token::Type::ASTERISK:         return "ASTERISK";
        case Token::Type::SLASH:            return "SLASH";
        case Token::Type::PERCENT:          return "PERCENT";
        case Token::Type::AMPERSAND:        return "AMPERSAND";
        case Token::Type::DOUBLE_AMPERSAND: return "DOUBLE_AMPERSAND";
        case Token::Type::PIPE:             return "PIPE";
        case Token::Type::DOUBLE_PIPE:      return "DOUBLE_PIPE";
        case Token::Type::IDENTIFIER:       return "IDENTIFIER";
        case Token::Type::HASH:             return "HASH";
        case Token::Type::TOK_EOF:          return "TOK_EOF";
        case Token::Type::TOK_ERROR:        return "TOK_ERROR";
        case Token::Type::FUNC_DEC:         return "FUNC_DEC";
        case Token::Type::FUNC_INL:         return "FUNC_INL";
        case Token::Type::FUNC_OUTL:        return "FUNC_OUTL";
        case Token::Type::RETURN:           return "RETURN";
        case Token::Type::CALL:             return "CALL";
        case Token::Type::KW_IF:            return "KW_IF";
        case Token::Type::KW_ELSE:          return "KW_ELSE";
        case Token::Type::KW_FOR:           return "KW_FOR";
        case Token::Type::KW_WHILE:         return "KW_WHILE";
        case Token::Type::KW_SWITCH:        return "KW_SWITCH";
        case Token::Type::KW_CASE:          return "KW_CASE";
        case Token::Type::KW_DEFAULT:       return "KW_DEFAULT";
        case Token::Type::KW_DO:            return "KW_DO";
        case Token::Type::KW_BREAK:         return "KW_BREAK";
        case Token::Type::KW_CONTINUE:      return "KW_CONTINUE";
        case Token::Type::KW_SIZEOF:        return "KW_SIZEOF";
        case Token::Type::KW_CLASS:         return "KW_CLASS";
        case Token::Type::KW_STRUCT:        return "KW_STRUCT";
        case Token::Type::KW_PRIVATE:       return "KW_PRIVATE";
        case Token::Type::KW_PUBLIC:        return "KW_PUBLIC";
        case Token::Type::DOUBLE_GREATER:   return "KW_DOUBLE_GREATER";
        case Token::Type::DOUBLE_LESS:      return "KW_DOUBLE_LESS";
        case Token::Type::CARET:            return "CARET";
        case Token::Type::TILDE:            return "TILDE";
        case Token::Type::KW_END:            return "END";
        case Token::Type::ENTRY:            return "ENTRY";
 
    }
    return "UNKNOWN";
}

