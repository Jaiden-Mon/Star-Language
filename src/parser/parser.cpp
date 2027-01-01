#include "parser.h"
#include "ast/asm_info.h"
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <algorithm>

 
bool Parser::is_at_end() {
    return tokens[current].type == Token::Type::TOK_EOF;
}
const Token& Parser::peek()     {
    return tokens[current]; 
}
const Token& Parser::peek_next()     {
    if (current + 1 >= tokens.size()) return tokens.back();
    return tokens[current + 1]; 
}
 
const Token& Parser::previous() { 
    return tokens[current - 1]; 
}
const Token& Parser::advance() {
    if (!is_at_end()) ++current;
    return previous();
}
 
bool Parser::check(Token::Type type) {
    return (peek().type == type);
}
 
bool Parser::match(Token::Type type) {
    if(check(type)){
        advance();
        return 1;
    }
    return 0;
}

 
parseErr Parser::error(const Token& tok, std::string msg) {
 
    std::string found = (tok.type == Token::Type::TOK_EOF) ? "end of file" : "'" + tok.lexeme + "'";
    return parseErr{(tok.line), msg + ", found " + found };
}
 
const Token& Parser::expect(Token::Type type, std::string msg) {
    if (check(type)) return advance();
    parseErr e = error(peek(), msg);
    if (current != 0) e.line = previous().line;
    throw e;
}
 
 
SectionDecl Parser::parse_section() {
    SectionDecl section;
    advance();                                                    // 'section'
    expect(Token::Type::DOT, "Expected '.' before section name");
    section.name.name = expect(Token::Type::IDENTIFIER, "Expected section name").lexeme;
    expect(Token::Type::COLON, "Expected ':' after section name");
    return section;
}
 
IncludeDirective Parser::parse_include() {
    IncludeDirective inc;
    advance();                                                    // '#'
    advance();                                                    // 'include'
    expect(Token::Type::LESS, "Expected '<' after #include");
    inc.library = expect(Token::Type::IDENTIFIER, "Expected library name").lexeme;
    expect(Token::Type::GREATER, "Expected '>' after library name");
    if (check(Token::Type::IDENTIFIER) && peek().lexeme == "from") {
        advance();
        expect(Token::Type::LESS, "Expected '<' after 'from'");
        inc.from = expect(Token::Type::IDENTIFIER, "Expected source library").lexeme;
        expect(Token::Type::GREATER, "Expected '>' after source library");
    }
    return inc;
}
ConfigDirective Parser::parse_config(){
    ConfigDirective con;
    advance();                                                    // '#'
    advance();                                                    // 'config'
    con.key = expect(Token::Type::IDENTIFIER, "Expected an identifier").lexeme;
    expect(Token::Type::COLON, " expected ':' after key");
    if(peek().type == Token::Type::INTEGER) {
        con.value = expect(Token::Type::INTEGER, "Expected a value").lexeme;
    }else {
        con.value = expect(Token::Type::IDENTIFIER, "Expected a value").lexeme;
    }
    
 
    return con;
}
 

DefineDirective Parser::parse_define() {
    DefineDirective def;
    advance(); advance();                                         // '#' 'define'
    def.name.name = expect(Token::Type::IDENTIFIER, "Expected a name after #define").lexeme;
    expect(Token::Type::COLON, "Expected ':' after define name");
    def.value = parse_expression();
    return def;
}

InitDirective Parser::parse_init(){
    InitDirective ini;
    advance(); advance();                                         // '#' 'init'
    ini.argument = expect(Token::Type::IDENTIFIER, "Expected a function name").lexeme;
    expect(Token::Type::LEFT_PAREN, "Expected '(' after function name");
    expect(Token::Type::RIGHT_PAREN, "Expected ')'");
    return ini;
}

VarDecl Parser::parse_let() {
    VarDecl let;
    advance(); advance();                                         // '#' 'let'
    let.name = expect(Token::Type::IDENTIFIER, "Expected a variable name").lexeme;
    expect(Token::Type::COLON, "Expected ':' after variable name");
    let.type = parse_type();
    if (match(Token::Type::LEFT_BRACKET)) {
        let.array_size = parse_expression();
        expect(Token::Type::RIGHT_BRACKET, "Expected ']' after array size");
    }
    if (match(Token::Type::EQUAL)) let.init = parse_expression();
    return let;
    
}

CallStmt  Parser::parse_top_level_call() { 
    CallStmt stmt;
    stmt.call = parse_call();
    expect(Token::Type::SEMICOLON, "Expected ';' after call");
    return stmt;
}
ClassDecl Parser::parse_class()  { return parse_class_like(false); }
ClassDecl Parser::parse_struct() { return parse_class_like(true); }

ClassDecl Parser::parse_class_like(bool is_struct) {
    using T = Token::Type;
    ClassDecl cls;
    cls.is_struct = is_struct;
    Visibility default_vis = is_struct ? Visibility::Public : Visibility::Private;

    advance();                                                   // 'class' / 'struct'
    cls.name.name = expect(T::IDENTIFIER, "Expected a name after class/struct").lexeme;

    if (match(T::COLON)) {                                       // : public A, private B
        do {
            BaseClass b;
            b.visibility = default_vis;
            if (match(T::KW_PUBLIC))       b.visibility = Visibility::Public;
            else if (match(T::KW_PRIVATE)) b.visibility = Visibility::Private;
            b.name.name = expect(T::IDENTIFIER, "Expected a base class name").lexeme;
            cls.bases.push_back(std::move(b));
        } while (match(T::COMMA));
    }

    expect(T::LEFT_CURLY, "Expected '{' to start the body");

    while (!check(T::RIGHT_CURLY) && !is_at_end()) {
        if (check(T::KW_PUBLIC) || check(T::KW_PRIVATE)) {       // public: / private:
            VisibilitySection s;
            s.visibility = advance().type == T::KW_PUBLIC ? Visibility::Public : Visibility::Private;
            expect(T::COLON, "Expected ':' after visibility");
            cls.sections.push_back(std::move(s));
            continue;
        }
        if (cls.sections.empty()) {                              // members before any label
            VisibilitySection s;
            s.visibility = default_vis;
            cls.sections.push_back(std::move(s));
        }
        size_t before = current;
        try {
            cls.sections.back().members.push_back(parse_class_member());
        } catch (const parseErr& e) {
            errors_.push_back(e);
            if (current == before) advance();
            synchronize_member();
        }
    }
    expect(T::RIGHT_CURLY, "Expected '}' at end of body");
    match(T::SEMICOLON);                                         // optional trailing ';'
    return cls;
}

class_member Parser::parse_class_member() {
    using T = Token::Type;
    switch (peek().type) {
        case T::FUNC_DEC: case T::FUNC_INL: case T::FUNC_OUTL:
            return parse_c_function();
        case T::SLASH:
            return parse_asm_function();
        case T::IDENTIFIER:
            if (peek_next().type == T::COLON) return parse_asm_function();   // name:
            return parse_field();
        default:
            throw error(peek(), "Expected a class member");
    }
}

void Parser::synchronize_member() {
    using T = Token::Type;
    int depth = 0;
    while (!is_at_end()) {
        T t = peek().type;
        if (depth == 0 && (t == T::RIGHT_CURLY || t == T::KW_PUBLIC || t == T::KW_PRIVATE
                           || t == T::FUNC_DEC || t == T::FUNC_INL || t == T::FUNC_OUTL))
            return;
        advance();
        if (t == T::LEFT_CURLY) depth++;
        else if (t == T::RIGHT_CURLY && --depth == 0) return;
        else if (t == T::SEMICOLON && depth == 0) return;
    }
}

FieldDecl Parser::parse_field() {
    using T = Token::Type;
    FieldDecl f;
    f.type = parse_type();
    f.name = expect(T::IDENTIFIER, "Expected a field name").lexeme;
    if (match(T::LEFT_BRACKET)) {
        f.array_size = parse_expression();
        expect(T::RIGHT_BRACKET, "Expected ']' after array size");
    }
    if (match(T::EQUAL)) f.init = parse_expression();
    expect(T::SEMICOLON, "Expected ';' after field");
    return f;
}

Entry Parser::parse_entry()
{
    advance();                                                    // '_start'
    expect(Token::Type::COLON, "Expected ':' after _start");
    return Entry{};
}

TopLevelItem Parser::parse_top_level_item() {
    uint32_t line = peek().line;
    Token::Type type = peek().type;
    const Token& next = peek_next();
 
    switch (type){
 
    case Token::Type::HASH:
        if(next.lexeme == "include") return TopLevelItem{parse_include(),line};
        if(next.lexeme == "config") return TopLevelItem{parse_config(),line};
        if(next.lexeme == "define") return TopLevelItem{parse_define(),line};
        if(next.lexeme == "init") return TopLevelItem{parse_init(),line};
        if(next.lexeme == "let") return TopLevelItem{parse_let(),line};
        break;
        
    case Token::Type::KW_SECTION:
        return TopLevelItem{parse_section(),line};
        
    case Token::Type::SLASH:
        return TopLevelItem{parse_asm_function(),line};
        
    case Token::Type::IDENTIFIER:
    
        if(next.type == Token::Type::COLON) return TopLevelItem{parse_asm_function(),line};
        break;
 
    case Token::Type::FUNC_DEC :
        return TopLevelItem{parse_c_function(),line};
 
    case Token::Type::FUNC_INL :
        return TopLevelItem{parse_c_function(),line};
 
    case Token::Type::FUNC_OUTL :
        return TopLevelItem{parse_c_function(),line};
 
    case Token::Type::CALL :
        return TopLevelItem{parse_top_level_call(),line};
 
    case Token::Type::KW_CLASS :
        return TopLevelItem{parse_class(),line};
    
    case Token::Type::KW_STRUCT :
        return TopLevelItem{parse_struct(),line};
    case Token::Type::ENTRY :
        return TopLevelItem{parse_entry(),line};
        
    default:
        break;
    }
    throw error(peek(), "Expected a declaration");
    
}

//Expressions:
TypeRef Parser::parse_type(){
    TypeRef t;
    t.name = expect(Token::Type::IDENTIFIER, "Expected a type name").lexeme;
    while(match(Token::Type::ASTERISK)) ++t.pointer_depth;
    return t;
}



expr_p Parser::parse_unary() {
    using T = Token::Type;
    switch (peek().type) {
        case T::NOT:   case T::MINUS:     case T::TILDE:
        case T::ASTERISK: case T::AMPERSAND:
        case T::PLUS_PLUS: case T::MINUS_MINUS: {
            std::string op = peek().lexeme;
            uint32_t line = peek().line;
            advance();
            expr_p operand = parse_unary();
            return make_expr(unary_expr{op, std::move(operand), false}, line);
        }
        default:
            return parse_postfix();
    }
}

int Parser::binary_prec(Token::Type t) {
    using T = Token::Type;
    switch (t) {
        case T::DOUBLE_PIPE:      return 1;
        case T::DOUBLE_AMPERSAND: return 2;
        case T::PIPE:             return 3;
        case T::CARET:            return 4;
        case T::AMPERSAND:        return 5;
        case T::EQUAL_EQUAL: case T::NOT_EQUAL:                                    return 6;
        case T::LESS: case T::GREATER: case T::LESS_EQUAL: case T::GREATER_EQUAL:  return 7;
        case T::DOUBLE_LESS: case T::DOUBLE_GREATER:                               return 8;
        case T::PLUS: case T::MINUS:                                               return 9;
        case T::ASTERISK: case T::SLASH: case T::PERCENT:                          return 10;
        default: return 0;   // not a binary operator
    }
}

expr_p Parser::parse_binary(int min_prec) {
    expr_p left = parse_unary();

    while (true) {
        int prec = binary_prec(peek().type);
        if (prec == 0 || prec < min_prec) break;

        // A '/' that starts a new asm function ("/name:") is not a division.
        if (label_follows()) break;

        std::string op = peek().lexeme;
        uint32_t line = peek().line;
        advance();
        expr_p right = parse_binary(prec + 1);
        left = make_expr(binary_expr{std::move(left), op, std::move(right)}, line);
    }
    return left;
}

static bool is_lvalue(const Expr& e) {
    if (std::holds_alternative<identifier>(e.node))  return true;
    if (std::holds_alternative<index_expr>(e.node))  return true;
    if (std::holds_alternative<suffix_expr>(e.node)) return true;
    if (auto* u = std::get_if<unary_expr>(&e.node))  return u->op == "*" && !u->postfix;
    return false;
}

expr_p Parser::parse_assignment() {
    using T = Token::Type;
    expr_p left = parse_binary(1);

    switch (peek().type) {
        case T::EQUAL: case T::PLUS_EQUAL: case T::MINUS_EQUAL:
        case T::ASTERISK_EQUAL: case T::SLASH_EQUAL: {
            if (!is_lvalue(*left)) throw error(peek(), "Invalid assignment target");
            std::string op = peek().lexeme;
            uint32_t line = peek().line;
            advance();
            expr_p value = parse_assignment();
            return make_expr(assign_expr{std::move(left), op, std::move(value)}, line);
        }
        default:
            return left;
    }
}

expr_p Parser::parse_primary() {
    uint32_t line = peek().line;

    switch (peek().type) {
        case Token::Type::INTEGER: {
            std::string text = advance().lexeme;
            return make_expr(literal{literal::Kind::Int, text}, line);
        }
        case Token::Type::FLOAT: {
            std::string text = advance().lexeme;
            return make_expr(literal{literal::Kind::Float, text}, line);
        }
        case Token::Type::STRING: {
            std::string text = advance().lexeme;
            text = text.substr(1, text.size() - 2);          // strip the quotes
            return make_expr(literal{literal::Kind::String, text}, line);
        }
        case Token::Type::IDENTIFIER: {
            return make_expr(identifier{advance().lexeme}, line);
        }
        case Token::Type::LEFT_PAREN: {
            advance();
            expr_p inner = parse_expression();
            expect(Token::Type::RIGHT_PAREN, "Expected ')' after expression");
            return inner;                                    // grouping needs no node
        }
        case Token::Type::KW_SIZEOF: {
            advance();
            expect(Token::Type::LEFT_PAREN, "Expected '(' after sizeof");
            sizeof_expr s;
            s.type_name = parse_type();
            expect(Token::Type::RIGHT_PAREN, "Expected ')' after type");
            return make_expr(std::move(s), line);
        }
        case Token::Type::CALL: {
            return make_expr(parse_call(), line);
        }
        case Token::Type::LEFT_CURLY: {
            advance();
            init_list_expr list;
            if (!check(Token::Type::RIGHT_CURLY)) {
                do {
                    if (check(Token::Type::RIGHT_CURLY)) break;   // allows a trailing comma
                    list.elements.push_back(parse_expression());
                } while (match(Token::Type::COMMA));
            }
            expect(Token::Type::RIGHT_CURLY, "Expected '}' after initializer list");
            return make_expr(std::move(list), line);
        }
        default:
            throw error(peek(), "Expected an expression");
    }
}

call_expr Parser::parse_call() {
    advance();                                                // 'call'
    call_expr call;
    call.callee.name = expect(Token::Type::IDENTIFIER, "Expected a function name after 'call'").lexeme;
    while (match(Token::Type::DOT))
    call.callee.name += "." + expect(Token::Type::IDENTIFIER, "Expected a name after '.'").lexeme;
    expect(Token::Type::LEFT_PAREN, "Expected '(' after function name");

    if (check(Token::Type::IDENTIFIER) && peek().lexeme == "void"
        && peek_next().type == Token::Type::RIGHT_PAREN) {
        advance();                                            // call main(void) -> no args
    } else if (!check(Token::Type::RIGHT_PAREN)) {
        do {
            call.args.push_back(parse_expression());
        } while (match(Token::Type::COMMA));
    }

    expect(Token::Type::RIGHT_PAREN, "Expected ')' after arguments");
    return call;
}

expr_p Parser::parse_postfix() {
    expr_p expr = parse_primary();

    while (true) {
        uint32_t line = peek().line;
        if(match(Token::Type::LEFT_BRACKET)) {
            expr_p index = parse_expression();
            expect(Token::Type::RIGHT_BRACKET, "expected  ']' after index");
            expr = make_expr(index_expr{std::move(expr), std::move(index)}, line);
        } else if (check(Token::Type::DOT) && !label_follows()) {
            advance();
            identifier suffix{expect(Token::Type::IDENTIFIER, "Expected a name after '.'").lexeme};
            expr = make_expr(suffix_expr{std::move(expr), std::move(suffix)}, line);

        } else if (check(Token::Type::PLUS_PLUS) || check(Token::Type::MINUS_MINUS)) {
            std::string op = advance().lexeme;
            expr = make_expr(unary_expr{op, std::move(expr), true}, line);

        } else {
            break;
        }

    }
    return expr;
}

expr_p Parser::parse_expression() { return parse_assignment(); }   // temporary

//Assembly functions:
//helpers
bool Parser::label_follows() {   // at "/name:" or ".name:"
    if (peek().type != Token::Type::SLASH && peek().type != Token::Type::DOT) return false;
    return current + 2 < tokens.size()
        && tokens[current + 1].type == Token::Type::IDENTIFIER
        && tokens[current + 2].type == Token::Type::COLON;
}

struct Arity { int min, max; };

static const std::unordered_map<std::string, Arity>& mnemonics() {
    static const std::unordered_map<std::string, Arity> m = {
        {"mov",{2,2}}, {"lea",{2,2}}, {"add",{2,2}}, {"sub",{2,2}}, {"cmp",{2,2}},
        {"xor",{2,2}}, {"and",{2,2}}, {"or",{2,2}},  {"test",{2,2}},
        {"shl",{2,2}}, {"shr",{2,2}}, {"imul",{1,3}},
        {"push",{1,1}}, {"pop",{1,1}}, {"inc",{1,1}}, {"dec",{1,1}},
        {"neg",{1,1}},  {"not",{1,1}}, {"int",{1,1}},
        {"jmp",{1,1}}, {"je",{1,1}}, {"jne",{1,1}}, {"jg",{1,1}}, {"jge",{1,1}},
        {"jl",{1,1}},  {"jle",{1,1}}, {"ja",{1,1}}, {"jb",{1,1}},
        {"ret",{0,0}}, {"nop",{0,0}}, {"syscall",{0,0}}, {"leave",{0,0}}, {"cdq",{0,0}},
    };
    return m;
}

static int64_t parse_int(const std::string& s) {
    if (s.size() > 2 && s[0] == '0') {
        if (s[1] == 'x' || s[1] == 'X') return (int64_t)std::stoull(s.substr(2), nullptr, 16);
        if (s[1] == 'b' || s[1] == 'B') return (int64_t)std::stoull(s.substr(2), nullptr, 2);
    }
    return (int64_t)std::stoull(s, nullptr, 10);
}

bool Parser::starts_asm_stmt() {
    using T = Token::Type;
    switch (peek().type) {
        case T::DOT: case T::RETURN: case T::KW_END:
            return true;
        case T::CALL:      // "call /f" and "call .l" are asm; "call f(...)" is a top-level call
            return peek_next().type == T::SLASH || peek_next().type == T::DOT;
        case T::FUNC_DEC:  // x86 'dec eax', not a C function declaration
            return peek_next().type == T::IDENTIFIER && is_register(peek_next().lexeme);
        case T::IDENTIFIER:
            return peek_next().type != T::COLON && !at_declaration();
        default:
            return false;
    }
}

std::string Parser::parse_asm_label_ref() {
    using T = Token::Type;
    if (match(T::SLASH)) return expect(T::IDENTIFIER, "Expected a function name after '/'").lexeme;
    if (match(T::DOT))   return "." + expect(T::IDENTIFIER, "Expected a label name after '.'").lexeme;
    throw error(peek(), "Expected '/name' or '.name'");
}

asm_operand Parser::parse_asm_operand() {
    using T = Token::Type;

    if (check(T::DOT)) {                                       // .label
        LabelOperand l;
        l.name.name = parse_asm_label_ref();
        return l;
    }
    if (match(T::LEFT_BRACKET)) {                              // [reg], [reg + x], [reg - x]
        MemoryOperand m;
        m.base.name = expect(T::IDENTIFIER, "Expected a base register").lexeme;
        if (check(T::PLUS) || check(T::MINUS)) {
            bool negative = check(T::MINUS);
            uint32_t line = advance().line;
            expr_p offset = parse_binary(10);                  // one term, so 4*2 works
            if (negative) offset = make_expr(unary_expr{"-", std::move(offset), false}, line);
            m.offset = std::move(offset);
        }
        expect(T::RIGHT_BRACKET, "Expected ']'");
        return m;
    }
    if (check(T::IDENTIFIER) && is_register(peek().lexeme)) {  // eax, rbp, ...
        return RegisterOperand{advance().lexeme};
    }
    expr_p e = parse_expression();                             // 5, 0x90000, *fact, numbers
    if (auto* lit = std::get_if<literal>(&e->node); lit && lit->k == literal::Kind::Int)
        return ImmediateOperand{parse_int(lit->raw_val)};
    return ExprOperand{std::move(e)};
}

AsmInstruction Parser::parse_asm_instruction() {
    using T = Token::Type;
    AsmInstruction inst;
    inst.mnemonic = advance().lexeme;                          // IDENTIFIER, or FUNC_DEC for 'dec'

    auto it = mnemonics().find(inst.mnemonic);
    if (it == mnemonics().end()) throw error(previous(), "Unknown instruction");
    Arity arity = it->second;

    for (int i = 0; i < arity.max; ++i) {
        if (i >= arity.min && (i == 0 || !check(T::COMMA))) break;
        if (i > 0) expect(T::COMMA, "Expected ',' between operands");
        inst.operands.push_back(parse_asm_operand());
    }
    return inst;
}

asm_stmt_variant Parser::parse_asm_stmt() {
    using T = Token::Type;
    switch (peek().type) {
        case T::DOT: {                                         // .label:
            AsmLabel l;
            l.name.name = parse_asm_label_ref();
            expect(T::COLON, "Expected ':' after label");
            return l;
        }
        case T::RETURN: advance(); return AsmReturnStmt{};
        case T::KW_END: advance(); return AsmEnd{};
        case T::CALL: {                                        // call /f  or  call .label
            advance();
            AsmCallStmt c;
            c.label.name = parse_asm_label_ref();
            return c;
        }
        default:
            return parse_asm_instruction();
    }
}

AsmFDecl Parser::parse_asm_function() {
    AsmFDecl fn;
    fn.skipped = match(Token::Type::SLASH);                    // "/name:" = skipped
    fn.name.name = expect(Token::Type::IDENTIFIER, "Expected a function name").lexeme;
    expect(Token::Type::COLON, "Expected ':' after function name");

    bool ended = false;
    while (starts_asm_stmt()) {
        if (ended && peek().type != Token::Type::DOT) break;
        uint32_t sline = peek().line;
        asm_stmt_variant s = parse_asm_stmt();
        ended = std::holds_alternative<AsmEnd>(s);
        fn.body.push_back(AsmStmt{std::move(s), sline});
    }
    return fn;
}

//C functions

CFuncDecl Parser::parse_c_function() {
    using T = Token::Type;
    CFuncDecl fn;

    while (check(T::FUNC_DEC) || check(T::FUNC_INL) || check(T::FUNC_OUTL)) {
        const Token& m = advance();
        FuncModifier mod = m.type == T::FUNC_DEC ? FuncModifier::Dec
                         : m.type == T::FUNC_INL ? FuncModifier::Inl
                                                 : FuncModifier::Outl;
        for (FuncModifier seen : fn.modifiers)
            if (seen == mod) throw error(m, "Duplicate function modifier");
        fn.modifiers.push_back(mod);
    }
    if (fn.modifiers.size() == 2 && fn.modifiers[0] != fn.modifiers[1]) {   // inl + outl contradict
        bool inl  = fn.modifiers[0] == FuncModifier::Inl  || fn.modifiers[1] == FuncModifier::Inl;
        bool outl = fn.modifiers[0] == FuncModifier::Outl || fn.modifiers[1] == FuncModifier::Outl;
        if (inl && outl) throw error(previous(), "A function can't be both 'inl' and 'outl'");
    }

    fn.return_type = parse_type();
    fn.name.name = expect(T::IDENTIFIER, "Expected a function name").lexeme;
    expect(T::LEFT_PAREN, "Expected '(' after function name");

    if (check(T::IDENTIFIER) && peek().lexeme == "void" && peek_next().type == T::RIGHT_PAREN) {
        advance();                                              // (void) -> no params
    } else if (!check(T::RIGHT_PAREN)) {
        do {
            if (match(T::DOT)) {                                // '...' must come last
                expect(T::DOT, "Expected '...'");
                expect(T::DOT, "Expected '...'");
                fn.variadic = true;
                break;
            }
            Param p;
            p.type = parse_type();
            p.name.name = expect(T::IDENTIFIER, "Expected a parameter name").lexeme;
            fn.params.push_back(std::move(p));
        } while (match(T::COMMA));
    }
    expect(T::RIGHT_PAREN, "Expected ')' after parameters");

    fn.body = parse_block();
    return fn;
}
BlockStmt Parser::parse_block() {
    BlockStmt block;
    expect(Token::Type::LEFT_CURLY, "Expected '{'");
    while (!check(Token::Type::RIGHT_CURLY) && !is_at_end()) {
        size_t before = current;
        try {
            block.statements.push_back(parse_statement());
        } catch (const parseErr& e) {
            errors_.push_back(e);
            if (current == before) advance();                   // guarantee progress
            synchronize_stmt();
        }
    }
    expect(Token::Type::RIGHT_CURLY, "Expected '}' at end of block");
    return block;
}

void Parser::synchronize_stmt() {
    using T = Token::Type;
    while (!is_at_end()) {
        if (previous().type == T::SEMICOLON) return;            // just finished a statement
        switch (peek().type) {
            case T::RIGHT_CURLY: case T::KW_IF: case T::KW_FOR: case T::KW_WHILE:
            case T::KW_DO: case T::KW_SWITCH: case T::KW_BREAK: case T::KW_CONTINUE:
            case T::RETURN:
                return;
            default: break;
        }
        advance();
    }
}

bool Parser::at_inline_asm() {
    using T = Token::Type;
    switch (peek().type) {
        case T::DOT:  return true;                              // .label:
        case T::CALL: return peek_next().type == T::SLASH || peek_next().type == T::DOT;
        case T::FUNC_DEC:
            return peek_next().type == T::IDENTIFIER && is_register(peek_next().lexeme);
        case T::IDENTIFIER:
            if (!mnemonics().count(peek().lexeme)) return false;
            switch (peek_next().type) {                         // "test = 5" is a variable, not an instruction
                case T::EQUAL: case T::PLUS_EQUAL: case T::MINUS_EQUAL:
                case T::ASTERISK_EQUAL: case T::SLASH_EQUAL:
                case T::PLUS_PLUS: case T::MINUS_MINUS:
                    return false;
                default: return true;
            }
        default: return false;
    }
}

bool Parser::at_declaration() {
    using T = Token::Type;
    if (!check(T::IDENTIFIER)) return false;
    size_t i = current + 1;
    while (i < tokens.size() && tokens[i].type == T::ASTERISK) ++i;
    if (i + 1 >= tokens.size() || tokens[i].type != T::IDENTIFIER) return false;
    switch (tokens[i + 1].type) {
        case T::EQUAL: case T::SEMICOLON: case T::LEFT_BRACKET: return true;
        default: return false;
    }
}

stmt_p Parser::parse_statement() {
    using T = Token::Type;
    uint32_t line = peek().line;

    switch (peek().type) {
        case T::LEFT_CURLY: return make_stmt(parse_block(), line);
        case T::KW_IF:      return parse_if();
        case T::KW_WHILE:   return parse_while();
        case T::KW_DO:      return parse_do_while();
        case T::KW_FOR:     return parse_for();
        case T::KW_SWITCH:  return parse_switch();
        case T::RETURN:     return parse_return();               // C-style return, with ';'
        case T::KW_BREAK:
            advance(); expect(T::SEMICOLON, "Expected ';' after 'break'");
            return make_stmt(BreakStmt{}, line);
        case T::KW_CONTINUE:
            advance(); expect(T::SEMICOLON, "Expected ';' after 'continue'");
            return make_stmt(ContinueStmt{}, line);
        default: break;
    }

    if (at_inline_asm()) return make_stmt(CInlineAsmStmt{parse_asm_stmt()}, line);
    if (at_declaration()) return parse_decl_stmt();
    return parse_expr_stmt();
}

stmt_p Parser::parse_decl_stmt() {
    using T = Token::Type;
    uint32_t line = peek().line;
    VarDecl d;
    d.type = parse_type();
    d.name = expect(T::IDENTIFIER, "Expected a variable name").lexeme;
    if (match(T::LEFT_BRACKET)) {
        d.array_size = parse_expression();
        expect(T::RIGHT_BRACKET, "Expected ']' after array size");
    }
    if (match(T::EQUAL)) d.init = parse_expression();
    expect(T::SEMICOLON, "Expected ';' after declaration");
    return make_stmt(std::move(d), line);
}

stmt_p Parser::parse_expr_stmt() {
    uint32_t line = peek().line;
    expr_p e = parse_expression();
    expect(Token::Type::SEMICOLON, "Expected ';' after expression");
    return make_stmt(ExprStmt{std::move(e)}, line);
}

stmt_p Parser::parse_return() {
    uint32_t line = advance().line;
    ReturnStmt r;
    if (!check(Token::Type::SEMICOLON)) r.val = parse_expression();
    expect(Token::Type::SEMICOLON, "Expected ';' after return");
    return make_stmt(std::move(r), line);
}

stmt_p Parser::parse_if() {
    using T = Token::Type;
    uint32_t line = advance().line;
    IfStmt s;
    expect(T::LEFT_PAREN, "Expected '(' after 'if'");
    s.condition = parse_expression();
    expect(T::RIGHT_PAREN, "Expected ')' after condition");
    s.then_b = parse_statement();
    if (match(T::KW_ELSE)) s.else_b = parse_statement();
    return make_stmt(std::move(s), line);
}

stmt_p Parser::parse_while() {
    using T = Token::Type;
    uint32_t line = advance().line;
    WhileStmt s;
    expect(T::LEFT_PAREN, "Expected '(' after 'while'");
    s.condition = parse_expression();
    expect(T::RIGHT_PAREN, "Expected ')' after condition");
    s.body = parse_statement();
    return make_stmt(std::move(s), line);
}

stmt_p Parser::parse_do_while() {
    using T = Token::Type;
    uint32_t line = advance().line;
    DoWhileStmt s;
    s.body = parse_statement();
    expect(T::KW_WHILE, "Expected 'while' after do-body");
    expect(T::LEFT_PAREN, "Expected '(' after 'while'");
    s.condition = parse_expression();
    expect(T::RIGHT_PAREN, "Expected ')' after condition");
    expect(T::SEMICOLON, "Expected ';' after do-while");
    return make_stmt(std::move(s), line);
}

stmt_p Parser::parse_for() {
    using T = Token::Type;
    uint32_t line = advance().line;
    ForStmt f;
    expect(T::LEFT_PAREN, "Expected '(' after 'for'");

    if (!match(T::SEMICOLON)) {                                  // init: declaration or expression
        f.init = at_declaration() ? parse_decl_stmt() : parse_expr_stmt();   // both eat their ';'
    }
    if (!check(T::SEMICOLON)) f.condition = parse_expression();
    expect(T::SEMICOLON, "Expected ';' after for condition");
    if (!check(T::RIGHT_PAREN)) {
        uint32_t uline = peek().line;
        f.update = make_stmt(ExprStmt{parse_expression()}, uline);
    }
    expect(T::RIGHT_PAREN, "Expected ')' after for clauses");
    f.body = parse_statement();
    return make_stmt(std::move(f), line);
}

stmt_p Parser::parse_switch() {
    using T = Token::Type;
    uint32_t line = advance().line;
    SwitchStmt s;
    expect(T::LEFT_PAREN, "Expected '(' after 'switch'");
    s.subject = parse_expression();
    expect(T::RIGHT_PAREN, "Expected ')' after switch subject");
    expect(T::LEFT_CURLY, "Expected '{' after switch");

    while (!check(T::RIGHT_CURLY) && !is_at_end()) {
        SwitchCase c;
        if (match(T::KW_CASE)) c.value = parse_expression();
        else if (!match(T::KW_DEFAULT)) throw error(peek(), "Expected 'case' or 'default'");
        expect(T::COLON, "Expected ':' after case label");
        while (!check(T::KW_CASE) && !check(T::KW_DEFAULT)
               && !check(T::RIGHT_CURLY) && !is_at_end())
            c.body.push_back(parse_statement());
        s.cases.push_back(std::move(c));
    }
    expect(T::RIGHT_CURLY, "Expected '}' after switch body");
    return make_stmt(std::move(s), line);
}



Program Parser::parse() {
    Program program;
    while (!is_at_end()) {
        size_t before = current;
        try {
            TopLevelItem item = parse_top_level_item();
            if (current == before)
                throw error(peek(), "internal error: parser made no progress");
            program.items.push_back(std::move(item));
        } catch (const parseErr& e) {
            errors_.push_back(e);
            if (current == before) advance();   // guarantee progress
            synchronize();
        }
    }
    return program;
}



void Parser::synchronize() {
    while (!is_at_end()) {
        switch (peek().type) {
            case Token::Type::HASH:      case Token::Type::KW_SECTION:
            case Token::Type::SLASH:     case Token::Type::FUNC_DEC:
            case Token::Type::FUNC_INL:  case Token::Type::FUNC_OUTL:
            case Token::Type::CALL:      case Token::Type::KW_CLASS:
            case Token::Type::KW_STRUCT: case Token::Type::ENTRY:
                return;
            case Token::Type::IDENTIFIER:
                if (peek_next().type == Token::Type::COLON) return;
                break;
            default: break;
        }
        advance();
    }
}

Parser::Parser(std::vector<Token> t) {
    for (auto& tok : t) {
        if (tok.type == Token::Type::TOK_ERROR) errors_.push_back({tok.line, tok.lexeme});
        else tokens.push_back(std::move(tok));
    }
}
const std::vector<parseErr> &Parser::errors() const { return errors_; }