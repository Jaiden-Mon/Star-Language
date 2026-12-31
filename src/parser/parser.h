#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "ast/ast.h"
#include "lexer/token.h"
 
struct parseErr {
    uint32_t line;
    std::string msg;
};
 
class Parser {
public:
    Parser(std::vector<Token> tokens);
    Program parse();
    const std::vector<parseErr>& errors() const;
 
private:
    std::vector<Token> tokens;
    size_t current = 0;
    std::vector<parseErr> errors_;
    
    
    bool is_at_end();
    const Token& advance();
    const Token& peek();
    const Token& peek_next();
    const Token& previous();
    bool check(Token::Type type);
    bool match(Token::Type type);
 
    parseErr error(const Token& t, std::string msg);
    const Token& expect(Token::Type type, std::string msg);
 
    TopLevelItem parse_top_level_item();
 
    void synchronize();
 
    SectionDecl parse_section();
    IncludeDirective parse_include();
    DefineDirective parse_define();
    InitDirective parse_init();
    ConfigDirective parse_config();
    VarDecl parse_let();
 
    AsmFDecl parse_asm_function();
    CFuncDecl parse_c_function();
    CallStmt parse_top_level_call();
    ClassDecl parse_class();
    ClassDecl parse_struct();
    Entry parse_entry();
    
    expr_p parse_expression();
    //Expressions

    expr_p parse_assignment();
    static int binary_prec(Token::Type t);
    expr_p parse_binary(int min_prec);
    expr_p parse_unary();
    expr_p parse_postfix();
    expr_p parse_primary();
    call_expr parse_call();
    TypeRef parse_type();
    
    //assembly functions
    bool label_follows();
    bool starts_asm_stmt();
    asm_stmt_variant parse_asm_stmt();
    AsmInstruction parse_asm_instruction();
    asm_operand parse_asm_operand();
    std::string parse_asm_label_ref();

    //C functions
    BlockStmt parse_block();
    stmt_p parse_statement();
    stmt_p parse_if();
    stmt_p parse_while();
    stmt_p parse_do_while();
    stmt_p parse_for();
    stmt_p parse_switch();
    stmt_p parse_return();
    stmt_p parse_decl_stmt();
    stmt_p parse_expr_stmt();
    bool at_inline_asm();
    bool at_declaration();
    void synchronize_stmt();

    //C++ style classes
    ClassDecl parse_class_like(bool is_struct);
    class_member parse_class_member();
    FieldDecl parse_field();
    void synchronize_member();
 
};

