#include "ast_dump.h"
#include "overloaded.h"
#include <variant>

namespace {

// Every std::visit below uses an overload set with one lambda per variant alternative.
// If you add a node to a variant in ast.h and forget it here, this file stops compiling.


std::string pad(int n) { return std::string(static_cast<size_t>(n), ' '); }

std::string quote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\t': out += "\\t";  break;
            default:   out += c;
        }
    }
    return out + "\"";
}

struct Dumper {
    bool show_lines = false;

    // ---------------------------------------------------------------- types, expressions
    // Expressions are always a single line.

    std::string type_str(const TypeRef& t) const {
        return t.name + std::string(static_cast<size_t>(t.pointer_depth), '*');
    }

    std::string expr_str(const expr_p& e) const {
        if (!e) return "<null>";
        return expr_str(*e);
    }

    std::string call_str(const call_expr& c) const {
        std::string s = "(call " + c.callee.name;
        for (const auto& a : c.args) s += " " + expr_str(a);
        return s + ")";
    }

    std::string expr_str(const Expr& e) const {
        return std::visit(overloaded{
            [&](const literal& n) -> std::string {
                return n.k == literal::Kind::String ? quote(n.raw_val) : n.raw_val;
            },
            [&](const identifier& n) -> std::string { return n.name; },
            [&](const binary_expr& n) -> std::string {
                return "(" + n.op + " " + expr_str(n.left) + " " + expr_str(n.right) + ")";
            },
            [&](const unary_expr& n) -> std::string {
                return std::string("(") + (n.postfix ? "post" : "pre") + n.op + " " + expr_str(n.operand) + ")";
            },
            [&](const assign_expr& n) -> std::string {
                return "(" + n.op + " " + expr_str(n.target) + " " + expr_str(n.value) + ")";
            },
            [&](const index_expr& n) -> std::string {
                return "(index " + expr_str(n.array) + " " + expr_str(n.index) + ")";
            },
            [&](const call_expr& n) -> std::string { return call_str(n); },
            [&](const sizeof_expr& n) -> std::string { return "(sizeof " + type_str(n.type_name) + ")"; },
            [&](const suffix_expr& n) -> std::string {
                return "(. " + expr_str(n.base) + " " + n.suffix.name + ")";
            },
            [&](const init_list_expr& n) -> std::string {
                std::string s = "{";
                for (size_t i = 0; i < n.elements.size(); ++i) {
                    if (i) s += " ";
                    s += expr_str(n.elements[i]);
                }
                return s + "}";
            },
        }, e.node);
    }

    // ---------------------------------------------------------------- asm (single line each)

    std::string operand_str(const asm_operand& op) const {
        return std::visit(overloaded{
            [&](const RegisterOperand& o) -> std::string { return "reg:" + o.name; },
            [&](const ImmediateOperand& o) -> std::string { return "imm:" + std::to_string(o.value); },
            [&](const MemoryOperand& o) -> std::string {
                return "mem:[" + o.base.name + (o.offset ? " " + expr_str(o.offset) : std::string()) + "]";
            },
            [&](const LabelOperand& o) -> std::string { return "label:" + o.name.name; },
            [&](const ExprOperand& o) -> std::string { return "expr:" + expr_str(o.value); },
        }, op);
    }

    std::string asm_stmt_str(const asm_stmt_variant& s) const {
        return std::visit(overloaded{
            [&](const AsmLabel& n) -> std::string { return "(label " + n.name.name + ")"; },
            [&](const AsmInstruction& n) -> std::string {
                std::string out = "(insn " + n.mnemonic;
                for (const auto& o : n.operands) out += " " + operand_str(o);
                return out + ")";
            },
            [&](const AsmCallStmt& n) -> std::string { return "(asm-call " + n.label.name + ")"; },
            [&](const AsmReturnStmt&) -> std::string { return "(asm-return)"; },
            [&](const AsmEnd&) -> std::string { return "(asm-end)"; },
        }, s);
    }

    // ---------------------------------------------------------------- statements
    // The returned text starts wherever the caller's cursor is. Any further lines are
    // indented relative to `ind`, which is the indentation of the line the text started on.

    // VarDecl and FieldDecl share the same layout, so one printer serves both.
    template <class V>
    std::string var_str(const char* tag, const V& v) const {
        std::string s = std::string("(") + tag + " " + v.name + " " + type_str(v.type);
        if (v.array_size) s += " (size " + expr_str(v.array_size) + ")";
        if (v.init)       s += " (init " + expr_str(v.init) + ")";
        return s + ")";
    }

    std::string block_str(const BlockStmt& b, int ind) const {
        std::string out = "(block";
        for (const auto& c : b.statements) out += "\n" + pad(ind + 2) + stmt_str(c, ind + 2);
        return out + ")";
    }

    std::string stmt_str(const stmt_p& p, int ind) const {
        if (!p) return "<null>";
        return stmt_str(*p, ind);
    }

    std::string stmt_str(const Stmt& s, int ind) const {
        return std::visit(overloaded{
            [&](const BlockStmt& n) -> std::string { return block_str(n, ind); },
            [&](const VarDecl& n) -> std::string { return var_str("var", n); },
            [&](const IfStmt& n) -> std::string {
                std::string out = "(if";
                out += "\n" + pad(ind + 2) + "cond: " + expr_str(n.condition);
                out += "\n" + pad(ind + 2) + "then: " + stmt_str(n.then_b, ind + 2);
                if (n.else_b) out += "\n" + pad(ind + 2) + "else: " + stmt_str(n.else_b, ind + 2);
                return out + ")";
            },
            [&](const ForStmt& n) -> std::string {
                std::string out = "(for";
                out += "\n" + pad(ind + 2) + "init: " + (n.init ? stmt_str(n.init, ind + 2) : std::string("<none>"));
                out += "\n" + pad(ind + 2) + "cond: " + (n.condition ? expr_str(n.condition) : std::string("<none>"));
                out += "\n" + pad(ind + 2) + "update: " + (n.update ? stmt_str(n.update, ind + 2) : std::string("<none>"));
                out += "\n" + pad(ind + 2) + "body: " + stmt_str(n.body, ind + 2);
                return out + ")";
            },
            [&](const WhileStmt& n) -> std::string {
                std::string out = "(while";
                out += "\n" + pad(ind + 2) + "cond: " + expr_str(n.condition);
                out += "\n" + pad(ind + 2) + "body: " + stmt_str(n.body, ind + 2);
                return out + ")";
            },
            [&](const DoWhileStmt& n) -> std::string {
                std::string out = "(do-while";
                out += "\n" + pad(ind + 2) + "body: " + stmt_str(n.body, ind + 2);
                out += "\n" + pad(ind + 2) + "cond: " + expr_str(n.condition);
                return out + ")";
            },
            [&](const SwitchStmt& n) -> std::string {
                std::string out = "(switch " + expr_str(n.subject);
                for (const auto& c : n.cases) {
                    out += "\n" + pad(ind + 2) + (c.value ? "(case " + expr_str(c.value) : std::string("(default"));
                    for (const auto& b : c.body) out += "\n" + pad(ind + 4) + stmt_str(b, ind + 4);
                    out += ")";
                }
                return out + ")";
            },
            [&](const BreakStmt&) -> std::string { return "(break)"; },
            [&](const ContinueStmt&) -> std::string { return "(continue)"; },
            [&](const ReturnStmt& n) -> std::string {
                return n.val ? "(return " + expr_str(n.val) + ")" : std::string("(return)");
            },
            [&](const ExprStmt& n) -> std::string { return "(expr " + expr_str(n.expr) + ")"; },
            [&](const CInlineAsmStmt& n) -> std::string { return "(inline-asm " + asm_stmt_str(n.stmt) + ")"; },
        }, s.node);
    }

    // ---------------------------------------------------------------- functions, classes

    std::string asm_func_str(const AsmFDecl& f, int ind) const {
        std::string out = "(asm-func " + f.name.name + (f.skipped ? " skipped" : "");
for (const auto& s : f.body) out += "\n" + pad(ind + 2) + asm_stmt_str(s.node);        return out + ")";
    }

    std::string c_func_str(const CFuncDecl& f, int ind) const {
        std::string mods;
        for (FuncModifier m : f.modifiers) {
            if (!mods.empty()) mods += " ";
            mods += m == FuncModifier::Dec ? "dec" : m == FuncModifier::Inl ? "inl" : "outl";
        }
        std::string params;
        for (const auto& p : f.params) {
            if (!params.empty()) params += " ";
            params += "(" + type_str(p.type) + " " + p.name.name + ")";
        }
        std::string out = "(func " + f.name.name;
        out += "\n" + pad(ind + 2) + "modifiers: " + (mods.empty() ? std::string("none") : mods);
        out += "\n" + pad(ind + 2) + "returns: " + type_str(f.return_type);
        out += "\n" + pad(ind + 2) + "params: " + (params.empty() ? std::string("none") : params);
        out += "\n" + pad(ind + 2) + "body: " + block_str(f.body, ind + 2);
        return out + ")";
    }

    std::string member_str(const class_member& m, int ind) const {
        return std::visit(overloaded{
            [&](const FieldDecl& n) -> std::string { return var_str("field", n); },
            [&](const CFuncDecl& n) -> std::string { return c_func_str(n, ind); },
            [&](const AsmFDecl& n) -> std::string { return asm_func_str(n, ind); },
        }, m);
    }

    std::string class_str(const ClassDecl& c, int ind) const {
        std::string out = std::string("(") + (c.is_struct ? "struct " : "class ") + c.name.name;
        std::string bases;
        for (const auto& b : c.bases) {
            if (!bases.empty()) bases += ", ";
            bases += std::string(b.visibility == Visibility::Public ? "public " : "private ") + b.name.name;
        }
        out += "\n" + pad(ind + 2) + "bases: " + (bases.empty() ? std::string("none") : bases);
        for (const auto& sec : c.sections) {
            out += "\n" + pad(ind + 2) + (sec.visibility == Visibility::Public ? "(public" : "(private");
            for (const auto& m : sec.members) out += "\n" + pad(ind + 4) + member_str(m, ind + 4);
            out += ")";
        }
        return out + ")";
    }

    // ---------------------------------------------------------------- top level

    std::string item_str(const TopLevelItem& it, int ind) const {
        std::string out = std::visit(overloaded{
            [&](const IncludeDirective& n) -> std::string {
                return "(include " + n.library + (n.from.empty() ? std::string() : " from " + n.from) + ")";
            },
            [&](const ConfigDirective& n) -> std::string { return "(config " + n.key + " " + n.value + ")"; },
            [&](const DefineDirective& n) -> std::string {
                return "(define " + n.name.name + " " + expr_str(n.value) + ")";
            },
            [&](const InitDirective& n) -> std::string { return "(init " + n.argument + ")"; },
            [&](const VarDecl& n) -> std::string { return var_str("var", n); },
            [&](const SectionDecl& n) -> std::string { return "(section " + n.name.name + ")"; },
            [&](const AsmFDecl& n) -> std::string { return asm_func_str(n, ind); },
            [&](const CFuncDecl& n) -> std::string { return c_func_str(n, ind); },
            [&](const CallStmt& n) -> std::string { return "(call-stmt " + call_str(n.call) + ")"; },
            [&](const ClassDecl& n) -> std::string { return class_str(n, ind); },
            [&](const Entry&) -> std::string { return "(entry)"; },
        }, it.node);
        if (show_lines) out = "@" + std::to_string(it.line) + " " + out;
        return out;
    }

    std::string program_str(const Program& p) const {
        std::string out = "(program";
        for (const auto& it : p.items) out += "\n  " + item_str(it, 2);
        return out + ")\n";
    }
};

} // namespace

std::string dump_expr(const Expr& e)    { Dumper d; return d.expr_str(e); }
std::string dump_stmt(const Stmt& s)    { Dumper d; return d.stmt_str(s, 0); }
std::string dump_program(const Program& p, bool show_lines) {
    Dumper d;
    d.show_lines = show_lines;
    return d.program_str(p);
}