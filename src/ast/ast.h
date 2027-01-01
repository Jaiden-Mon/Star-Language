#pragma once
#include <vector>
#include <string>
#include <memory>
#include <variant>
#include <utility>
#include <cstdint>

using std::string;

// TYPES:

struct TypeRef {
    string name;
    int pointer_depth = 0;     // int32 -> 0, int32* -> 1, int32** -> 2
};

struct identifier{
    string name;
};

//EXPRESIONS:

struct Expr;
using expr_p = std::unique_ptr<Expr>;

struct literal {
    enum class Kind {Int, Float, String};
    Kind k = Kind::Int;

    string raw_val;

};
struct binary_expr {
    expr_p left;
    string op;
    expr_p right;
};
struct unary_expr {
    string op;
    expr_p operand;
    bool postfix = false;      // i++ -> true, ++i -> false
};
struct assign_expr{
    expr_p target;
    string op;
    expr_p value;
};
struct index_expr{
    expr_p array;
    expr_p index;
};
struct call_expr {
    identifier callee;
    std::vector<expr_p> args;
};
struct sizeof_expr {
    TypeRef type_name;
};
struct suffix_expr {
    expr_p base;
    identifier suffix;
};
struct init_list_expr {
    std::vector<expr_p> elements;   // {2, 3, 4, 5, 6}
};

using expr_variant = std::variant<
    literal,
    identifier,
    binary_expr,
    unary_expr,
    assign_expr,
    index_expr,
    call_expr,
    sizeof_expr,
    suffix_expr,
    init_list_expr
>;

struct Expr {
    expr_variant node;
    uint32_t line = 0;
};

template <class T>
expr_p make_expr(T&& node, uint32_t line) {
    return std::make_unique<Expr>(Expr{expr_variant(std::forward<T>(node)), line});
}



//ASM OPERANDS AND STATEMENTS

//OPERANDS:
//no need for wrappers

struct RegisterOperand {
    string name;
};
struct ImmediateOperand {
    int64_t value = 0;
};
struct MemoryOperand {
    RegisterOperand base;
    expr_p offset;
};
struct LabelOperand {          // jg .recurse
    identifier name;
};
struct ExprOperand {           // mov *fact, eax
    expr_p value;
};

using asm_operand = std::variant <
    RegisterOperand,
    ImmediateOperand,
    MemoryOperand,
    LabelOperand,
    ExprOperand
>;

//STATEMENTS:

struct AsmLabel {
    identifier name;
};
struct AsmInstruction {
    string mnemonic;
    std::vector<asm_operand> operands;
};
struct AsmCallStmt {
    identifier label;
};
struct AsmReturnStmt {/*empty*/};
struct AsmEnd {/*empty*/};

using asm_stmt_variant = std::variant<
    AsmLabel,
    AsmInstruction,
    AsmCallStmt,
    AsmReturnStmt,
    AsmEnd
>;



//STATEMENTS:
struct Stmt;
using stmt_p = std::unique_ptr<Stmt>;

struct BlockStmt {
    std::vector <stmt_p> statements;
};
struct VarDecl {
    string name;
    TypeRef type;
    expr_p array_size;
    expr_p init;
};
struct IfStmt {
    expr_p condition;
    stmt_p then_b;
    stmt_p else_b;
};
struct ForStmt {
    stmt_p init;
    expr_p condition;
    stmt_p update;
    stmt_p body;
};
struct WhileStmt {
    expr_p condition;
    stmt_p body;
};
struct DoWhileStmt {
    stmt_p body;
    expr_p condition;
};
struct SwitchCase { //helper for the actual thing
    expr_p value;
    std::vector<stmt_p> body;
};

struct SwitchStmt {
    expr_p subject;
    std::vector<SwitchCase> cases;
};
struct BreakStmt {/*empty*/};
struct ContinueStmt {/*empty*/};
struct ReturnStmt {
    expr_p val;
};
struct ExprStmt {
    expr_p expr;
};
struct CInlineAsmStmt {
    asm_stmt_variant stmt;
};

using stmt_variant = std::variant <
    BlockStmt,
    VarDecl,
    IfStmt,
    ForStmt,
    WhileStmt,
    DoWhileStmt,
    SwitchStmt,
    BreakStmt,
    ContinueStmt,
    ReturnStmt,
    ExprStmt,
    CInlineAsmStmt
>;

struct Stmt {
    stmt_variant node;
    uint32_t line = 0;
};

template <class T>
stmt_p make_stmt(T&& node, uint32_t line) {
    return std::make_unique<Stmt>(Stmt{stmt_variant(std::forward<T>(node)), line});
}



//TOP LEVEL STUFF

//DIRECTIVES (the things that act like compiler flags):
struct IncludeDirective {
    string library;
    string from;
};
struct ConfigDirective {
    string key;
    string value;
};
struct DefineDirective {
    identifier name;
    expr_p value;
};
struct InitDirective {
    string argument;
    
};



struct SectionDecl{
    identifier name;
};
struct AsmStmt {
    asm_stmt_variant node;
    uint32_t line = 0;
};
struct AsmFDecl {
    bool skipped = false;
    identifier name;
    std::vector<AsmStmt> body;
};
enum class FuncModifier { Dec, Outl, Inl };

struct Param {
    TypeRef type;
    identifier name;
};

struct CFuncDecl {
    std::vector<FuncModifier> modifiers;
    TypeRef return_type;
    identifier name;
    std::vector<Param> params;
    bool variadic = false;     // 'f(char* fmt, ...)'
    BlockStmt body;
    uint32_t line;
};
struct CallStmt {
    call_expr call;
};

enum class Visibility { Public, Private };

struct FieldDecl {
    string name;
    TypeRef type;
    expr_p array_size;
    expr_p init;
    uint32_t line;
};

using class_member = std::variant<
    FieldDecl,
    CFuncDecl,
    AsmFDecl
>;

struct VisibilitySection {
    Visibility visibility = Visibility::Public;
    std::vector<class_member> members;
};

struct BaseClass {
    Visibility visibility = Visibility::Public;
    identifier name;
};

struct ClassDecl {
    identifier name;
    std::vector<BaseClass> bases;
    bool is_struct = false;
    std::vector<VisibilitySection> sections;
};
struct Entry {
    //empty
};

using top_level_variant = std::variant<
    IncludeDirective,
    ConfigDirective,
    DefineDirective,
    InitDirective,
    VarDecl,
    SectionDecl,
    AsmFDecl,
    CFuncDecl,
    CallStmt,
    ClassDecl,
    Entry
    
>;

struct TopLevelItem {
    top_level_variant node;
    uint32_t line = 0;
};

struct Program {
    std::vector<TopLevelItem> items;
};