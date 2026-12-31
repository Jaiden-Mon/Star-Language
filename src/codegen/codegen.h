#pragma once
#include <string>
#include <unordered_map>
#include <vector>
#include "ast/ast.h"
#include "sema/sema.h"

class CodeGen {
public:
    CodeGen(const Program& program, Sema& sema) : program(program), sema(sema) {}
    std::string generate();      // throws std::runtime_error on anything not supported yet

private:
    const Program& program;
    Sema& sema;

    std::string* out = nullptr;  // the buffer being written to
    std::string ret_label;       // epilogue of the current function
    Type ret_type;               // return type of the current function
    int label_count = 0;
    std::string data;                                // the '.data' section
    std::string bss;                                 // globals with no initial value
    std::vector<std::string> break_labels;           // innermost last
    std::vector<std::string> continue_labels;        // loops only, not 'switch'
    std::unordered_map<const VarInfo*, int> slots;   // variable -> bytes below rbp

    void emit(const std::string& s)  { *out += "    " + s + "\n"; }
    void label(const std::string& s) { *out += s + ":\n"; }

    std::string new_label()          { return "..@L" + std::to_string(label_count++); }

    void gen_unary(const Expr& e, const unary_expr& u);
    void gen_binary(const Expr& e, const binary_expr& b);
    void gen_logical(const binary_expr& b);          // && and ||, short-circuit
    void extend(const Type& t);                      // widen al/ax/eax into rax
    void convert(const Type& to);                    // value in rax -> type 'to'
    Type scalar_operand(const Expr& e);              // its type; integer or pointer

    int  layout_frame(const FuncInfo& info, uint32_t line);      // fills 'slots'
    std::string frame_address(const VarInfo& v, uint64_t plus = 0);
    void gen_address(const Expr& e);                 // the address of 'e' -> rax
    void load(const Type& t, const std::string& addr);           // memory -> rax
    void store(const Type& t, const std::string& addr);          // rax -> memory
    int  element_size(const Type& pointer);
    void gen_local(const VarDecl& d, uint32_t line);
    void gen_global(const VarDecl& d, uint32_t line);
    std::string add_string(const std::string& raw, uint64_t pad_to = 0);   // returns its label
    std::string static_value(const Expr& e);         // a global's initial value, for NASM

    struct AsmText { std::string text; bool is_address = false; };    // address: needs 'lea'
    void gen_asm_function(const AsmFDecl& f);
    void gen_asm(const asm_stmt_variant& s, uint32_t line);          // inline or in a function
    void gen_instruction(const AsmInstruction& i, uint32_t line);
    AsmText asm_operand_text(const asm_operand& o, bool sized, uint32_t line);
    AsmText asm_expr_text(const Expr& e, bool sized);
    std::string variable_place(const VarInfo& v);                    // "[rbp - 8]", "[v_x]"
    void apply(const std::string& op, const Type& lt, const Type& rt, uint32_t line);  // rax op rcx
    void gen_assign(const assign_expr& a, uint32_t line);
    void gen_function(const CFuncDecl& f, uint32_t line);
    void gen_stmt(const Stmt& s);
    void jump_if_false(const Expr& condition, const std::string& target);
    void gen_loop_body(const Stmt& body, const std::string& brk, const std::string& cont);
    void gen_switch(const SwitchStmt& s);
    void gen_expr(const Expr& e);                    // leaves the value in rax
    void gen_call(const call_expr& c, uint32_t line);
};