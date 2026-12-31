#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include "ast/ast.h"
#include "types.h"
#include <unordered_set>
#include <optional>
#include <deque>



struct SemaError { uint32_t line; std::string msg; };

struct DefineSymbol { const DefineDirective* decl; uint32_t line; };
struct GlobalSymbol { const VarDecl*         decl; uint32_t line; };
struct ClassSymbol  { const ClassDecl*       decl; uint32_t line; };

struct FuncSymbol {
    enum class Kind { Asm, C } kind = Kind::C;
    const AsmFDecl*  asm_decl = nullptr;
    const CFuncDecl* c_decl   = nullptr;
    uint32_t line    = 0;
    bool     skipped = false;     // "/name:" or a 'dec' function
};

struct SymbolTable {
    std::unordered_map<std::string, DefineSymbol> defines;
    std::unordered_map<std::string, GlobalSymbol> globals;
    std::unordered_map<std::string, FuncSymbol>   functions;
    std::unordered_map<std::string, ClassSymbol>  classes;
    std::unordered_map<std::string, std::string>  config;
};

// ---- what codegen reads. All of it is only complete when errors() is empty.

// A named thing: global, parameter, local, class field (inside a method) or #define.
struct VarInfo {
    enum class Kind { Global, Param, Local, Field, Const };
    Kind kind = Kind::Local;
    std::string name;
    std::optional<Type> type;                 // element type for arrays; empty only after an error
    uint64_t count = 1;                       // number of elements
    bool is_array = false;
    std::optional<int64_t> value;             // Const: set when the #define is an integer
    const Expr* init = nullptr;               // Const: the #define's expression (strings, '&global')
    const FieldDecl* field = nullptr;         // Field
    uint64_t offset = 0;                      // Field: bytes from the start of the object
    int bit_offset = 0;                       // Field: only for plain 'bit' fields
    uint32_t line = 0;
};

// What a '.name' expression refers to.
struct MemberInfo {
    const FieldDecl* field = nullptr;
    const ClassDecl* owner = nullptr;
    Type type;                                // element type for arrays
    uint64_t offset = 0;                      // bytes from the start of the object, bases included
    int bit_offset = 0;
    uint64_t count = 1;
    bool is_array = false;
};

struct FuncInfo {
    std::optional<Type> return_type;
    std::vector<const VarInfo*> params;       // in order
    std::vector<const VarInfo*> locals;       // every local, in every nested scope
};

struct InitCall { std::string name; uint32_t line; };

class Sema {
public:
    explicit Sema(const Program& program);
    void analyze();
    const std::vector<SemaError>& errors() const { return errors_; }
    const SymbolTable& symbols() const { return sym; }
    const Type* type_of(const Expr& e) const {
        auto it = expr_types_.find(&e);
        return it == expr_types_.end() ? nullptr : &it->second;
    }

    // Memory layout of a class (step 3b). bit_offset is only used by plain 'bit' fields.
    struct FieldLayout { uint64_t byte_offset = 0; int bit_offset = 0; };
    struct ClassLayout {
        uint64_t size = 1;
        uint64_t align = 1;
        std::unordered_map<const FieldDecl*, FieldLayout> fields;          // own fields only
        std::unordered_map<const ClassDecl*, uint64_t> base_offsets;       // direct bases
    };
    const ClassLayout* layout_of(const ClassDecl& c) const {
        auto it = layouts_.find(&c);
        return it == layouts_.end() ? nullptr : &it->second;
    }
    uint64_t size_of(const Type& t);          // bytes; knows about classes (a bit is 1 byte)

    // Identifier expression -> what it names. Declaration (global or local) -> its variable.
    const VarInfo* var_of(const Expr& e) const       { return lookup_in(refs_, &e); }
    const VarInfo* var_of(const VarDecl& d) const    { return lookup_in(decls_, &d); }
    const MemberInfo* member_of(const Expr& e) const {
        auto it = members_.find(&e);
        return it == members_.end() ? nullptr : &it->second;
    }
    const FuncInfo* info_of(const CFuncDecl& f) const {
        auto it = funcs_.find(&f);
        return it == funcs_.end() ? nullptr : &it->second;
    }
    // Recorded for: sizeof, case values, global initializers, and constant asm operands and offsets.
    std::optional<int64_t> const_of(const Expr& e) const {
        auto it = consts_.find(&e);
        if (it == consts_.end()) return std::nullopt;
        return it->second;
    }
    const std::vector<InitCall>& init_calls() const { return init_calls_; }

private:
    std::optional<Type> resolve_type(const TypeRef& r, uint32_t line, bool report = true);
    std::optional<Type> check_var_type(const TypeRef& r, const std::string& what, uint32_t line);
    void check_func_sig(const CFuncDecl& f, uint32_t line);
    void check_signatures();
    
    const Program& program;
    SymbolTable sym;
    std::vector<SemaError> errors_;
    std::unordered_map<std::string, uint32_t> names_;   // every top-level name -> line declared

    std::vector<InitCall> init_calls_;                   // '#init f()', checked in pass 2

    // data for codegen
    std::deque<VarInfo> var_store_;                      // a deque: pointers stay valid
    std::unordered_map<const Expr*, const VarInfo*> refs_;
    std::unordered_map<const VarDecl*, const VarInfo*> decls_;
    std::unordered_map<const Expr*, MemberInfo> members_;
    std::unordered_map<const CFuncDecl*, FuncInfo> funcs_;
    std::unordered_map<const Expr*, int64_t> consts_;
    std::unordered_map<std::string, VarInfo*> global_vars_;
    std::unordered_map<std::string, VarInfo*> define_vars_;
    FuncInfo* cur_info_ = nullptr;

    template <class K>
    static const VarInfo* lookup_in(const std::unordered_map<K, const VarInfo*>& m, K key) {
        auto it = m.find(key);
        return it == m.end() ? nullptr : it->second;
    }
    VarInfo& new_var(VarInfo::Kind kind, const std::string& name, std::optional<Type> type, uint32_t line);
    void set_array(VarInfo& v, const Expr* array_size);
    void declare_globals();

    void error(uint32_t line, std::string msg);
    bool declare_name(const std::string& name, uint32_t line);

    void collect();
    void collect_config(const ConfigDirective& c, uint32_t line);
    void check_class_members(const ClassDecl& c, uint32_t line);

    // pass 2a: resolution
    std::vector<std::unordered_map<std::string, VarInfo*>> scopes_;
    int loop_depth_ = 0;
    int switch_depth_ = 0;

    void resolve();
    void push_scope();
    void pop_scope();
    VarInfo* declare_local(VarInfo::Kind kind, const std::string& name, std::optional<Type> t,
                           const Expr* array_size, uint32_t line);
    
        // ---- step 3a
    struct FieldHit {
        const FieldDecl* field; const ClassDecl* owner; Visibility vis;
        uint64_t offset; int bit_offset;
    };

    std::unordered_map<const Expr*, Type> expr_types_;
    std::unordered_map<std::string, std::optional<Type>> define_types_;
    std::unordered_set<std::string> typing_defines_;   // cycle detection while typing a #define
    std::unordered_set<std::string> const_stack_;      // cycle detection while evaluating one
    const ClassDecl* cur_class_ = nullptr;

    VarInfo* find_local(const std::string& name) const;
    VarInfo* lookup(const std::string& name);             // local, global, then #define
    VarInfo* define_var(const std::string& name);
    std::optional<Type> define_type(const std::string& name);

    std::optional<Type> type_node(const Expr& e);
    std::optional<Type> resolve_value(const Expr& e);      // like resolve_expr, but rejects void
    std::optional<Type> resolve_value(const expr_p& e);
    std::optional<Type> binary_result(const std::string& op, const Type& l, const Type& r, uint32_t line);
    std::optional<FieldHit> find_field(const ClassDecl& c, const std::string& name,
                                       std::unordered_set<const ClassDecl*>& seen);
    bool check_lvalue(const Expr& e, uint32_t line, const char* action, bool allow_array);
    bool check_convert(const Type& from, const Type& to, const Expr* src, uint32_t line,
                       const std::string& ctx = "");
    std::optional<int64_t> eval_const(const Expr& e, std::string& why);

    // ---- step 3b
    std::optional<Type> cur_ret_;                      // return type of the function being checked
    std::string cur_func_;
    std::unordered_map<const ClassDecl*, ClassLayout> layouts_;
    std::unordered_set<const ClassDecl*> laying_out_;

    void check_condition(const expr_p& e, const char* what);
    std::optional<int64_t> require_const(const Expr& e, const std::string& what);
    bool is_const_init(const Expr& e);
    void check_declaration(const std::optional<Type>& decl_type, const std::string& name,
                           const expr_p& array_size, const expr_p& init, bool const_init);
    const ClassLayout* compute_layout(const ClassDecl& c);
    uint64_t align_of(const Type& t);
    void check_layouts();

    std::optional<Type> resolve_expr(const expr_p& e);
    std::optional<Type> resolve_expr(const Expr& e);
    std::optional<Type> resolve_call(const call_expr& c, uint32_t line);

    void resolve_stmt(const stmt_p& s);
    void resolve_stmt(const Stmt& s);
    void resolve_scoped(const stmt_p& s);      // a sub-statement gets its own scope
    void resolve_c_function(const CFuncDecl& f, uint32_t line);

    // pass 2b
    std::unordered_map<std::string, uint32_t> labels_;   // local labels of the current function

    void declare_label(const std::string& name, uint32_t line);
    void collect_inline_labels(const Stmt& s);
    void resolve_label_ref(const std::string& name, uint32_t line);
    void resolve_asm_function(const AsmFDecl& f);
    void resolve_asm_stmt(const asm_stmt_variant& s, uint32_t line);
    void resolve_asm_instruction(const AsmInstruction& i, uint32_t line);
    // The shape of an asm operand, as far as x86 cares.
    struct Operand {
        enum class Kind { Invalid, Reg, Const, Mem, Address, Label };
        Kind kind = Kind::Invalid;
        uint64_t size = 0;                     // bytes; 0 = taken from the other operand
        std::optional<int64_t> value;          // Const
        std::string text;                      // for error messages
    };
    Operand resolve_asm_operand(const asm_operand& o, uint32_t line);
    Operand expr_operand(const Expr& e, uint32_t line);
    void check_inheritance();
    void resolve_class(const ClassDecl& c, uint32_t line);
    void add_fields_to_scope(const ClassDecl& c, bool own, uint64_t base_offset,
                             std::unordered_set<const ClassDecl*>& seen);
};