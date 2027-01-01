#include "codegen.h"
#include <stdexcept>
#include <variant>
#include "sema/types.h"

// Where the first six arguments arrive, at each width.
static const char* arg_regs[4][6] = {
    {"dil", "sil", "dl",  "cl",  "r8b", "r9b"},
    {"di",  "si",  "dx",  "cx",  "r8w", "r9w"},
    {"edi", "esi", "edx", "ecx", "r8d", "r9d"},
    {"rdi", "rsi", "rdx", "rcx", "r8",  "r9"},
};

static int width_index(const Type& t) {              // 0..3 for 1, 2, 4, 8 bytes
    const uint64_t bits = t.size_bits();
    return bits <= 8 ? 0 : bits == 16 ? 1 : bits == 32 ? 2 : 3;
}

static bool is_signed_type(const Type& t) {
    return !t.is_pointer() && (t.base == Type::Base::Int || t.base == Type::Base::Char);
}

static const char* size_name[] = {"byte", "word", "dword", "qword"};
static const char* data_name[] = {"db", "dw", "dd", "dq"};

// Prefixed, so a VNM name like 'loop' or 'eax' can't clash with NASM.
static std::string symbol(const std::string& name) { return "v_" + name; }

[[noreturn]] static void unsupported(uint32_t line, const std::string& what) {
    throw std::runtime_error(std::to_string(line) + ": codegen: " + what + " not supported yet");
}

std::string CodeGen::generate() {
    std::string functions, start;
    bool started = false;               // have we passed '_start:'?
    bool returns_int = false;           // does the last top-level call give an integer?

    for (const auto& item : program.items) {
        if (auto* f = std::get_if<CFuncDecl>(&item.node)) {
            out = &functions;
            gen_function(*f, item.line);
        } else if (std::holds_alternative<Entry>(item.node)) {
            started = true;
        } else if (auto* c = std::get_if<CallStmt>(&item.node)) {
            if (!started) continue;     // execution begins at _start
            out = &start;
            gen_call(c->call, item.line);
            const auto& fn = sema.symbols().functions.at(c->call.callee.name);
            returns_int = fn.c_decl && sema.info_of(*fn.c_decl)->return_type->is_integer();
        } else if (auto* a = std::get_if<AsmFDecl>(&item.node)) {
            out = &functions;
            gen_asm_function(*a);
            if (started && !a->skipped) {    // falling into it is a call with no value
                out = &start;
                emit("call " + symbol(a->name.name));
                returns_int = false;
            }
        } else if (auto* d = std::get_if<VarDecl>(&item.node)) {
            gen_global(*d, item.line);
        }
    }

    if (!sema.init_calls().empty()) unsupported(sema.init_calls()[0].line, "#init");

    out = &start;
    emit(returns_int ? "mov edi, eax" : "xor edi, edi");
    emit("mov eax, 0x2000001        ; exit");
    emit("syscall");

    std::string text = "default rel\nglobal _start\n\nsection .text\n_start:\n" + start + "\n" + functions;
    if (!data.empty()) text += "\nsection .data\n" + data;
    if (!bss.empty())  text += "\nsection .bss\n" + bss;
    return text;
}

void CodeGen::gen_function(const CFuncDecl& f, uint32_t line) {
    // '..@' labels don't interfere with the '.local' labels of inline asm
    ret_label = new_label();
    const FuncInfo& info = *sema.info_of(f);
    ret_type = *info.return_type;
    const int frame = layout_frame(info, line);

    label(symbol(f.name.name));
    emit("push rbp");
    emit("mov rbp, rsp");
    if (frame) emit("sub rsp, " + std::to_string(frame));
    for (size_t i = 0; i < info.params.size(); ++i) {   // registers -> their slots
        const VarInfo& p = *info.params[i];
        if (!p.type->is_scalar()) unsupported(line, "this parameter type");
        const int w = width_index(*p.type);
        emit(std::string("mov ") + size_name[w] + " " + frame_address(p) + ", " + arg_regs[w][i]);
    }
    if (f.variadic) {                                   // the other registers -> 'va'
        for (const VarInfo* v : info.locals) {
            if (v->name != "va") continue;
            for (size_t i = f.params.size(); i < 6; ++i)
                emit("mov qword " + frame_address(*v, 8 * (i - f.params.size())) + ", " + arg_regs[3][i]);
            break;                                      // the first 'va' is the built-in one
        }
    }
    for (const auto& s : f.body.statements) gen_stmt(*s);
    label(ret_label);
    emit("leave");
    emit("ret");
}

void CodeGen::gen_stmt(const Stmt& s) {
    if (auto* block = std::get_if<BlockStmt>(&s.node)) {
        for (const auto& inner : block->statements) gen_stmt(*inner);
    } else if (auto* r = std::get_if<ReturnStmt>(&s.node)) {
        if (r->val) {
            gen_expr(*r->val);
            if (!ret_type.is_scalar()) unsupported(s.line, "returning this type");
            convert(ret_type);
        }
        emit("jmp " + ret_label);
    } else if (auto* d = std::get_if<VarDecl>(&s.node)) {
        gen_local(*d, s.line);
    } else if (auto* a = std::get_if<CInlineAsmStmt>(&s.node)) {
        gen_asm(a->stmt, s.line);
    } else if (auto* e = std::get_if<ExprStmt>(&s.node)) {
        gen_expr(*e->expr);
    } else if (auto* i = std::get_if<IfStmt>(&s.node)) {
        const std::string otherwise = new_label(), end = new_label();
        jump_if_false(*i->condition, otherwise);
        gen_stmt(*i->then_b);
        emit("jmp " + end);
        label(otherwise);
        if (i->else_b) gen_stmt(*i->else_b);
        label(end);
    } else if (auto* w = std::get_if<WhileStmt>(&s.node)) {
        const std::string top = new_label(), end = new_label();
        label(top);
        jump_if_false(*w->condition, end);
        gen_loop_body(*w->body, end, top);
        emit("jmp " + top);
        label(end);
    } else if (auto* dw = std::get_if<DoWhileStmt>(&s.node)) {
        const std::string top = new_label(), test = new_label(), end = new_label();
        label(top);
        gen_loop_body(*dw->body, end, test);
        label(test);                                 // 'continue' still checks the condition
        jump_if_false(*dw->condition, end);
        emit("jmp " + top);
        label(end);
    } else if (auto* f = std::get_if<ForStmt>(&s.node)) {
        const std::string top = new_label(), next = new_label(), end = new_label();
        if (f->init) gen_stmt(*f->init);
        label(top);
        if (f->condition) jump_if_false(*f->condition, end);
        gen_loop_body(*f->body, end, next);
        label(next);                                 // 'continue' must still run the update
        if (f->update) gen_stmt(*f->update);
        emit("jmp " + top);
        label(end);
    } else if (auto* sw = std::get_if<SwitchStmt>(&s.node)) {
        gen_switch(*sw);
    } else if (std::holds_alternative<BreakStmt>(s.node)) {
        emit("jmp " + break_labels.back());          // sema guarantees we're inside something
    } else if (std::holds_alternative<ContinueStmt>(s.node)) {
        emit("jmp " + continue_labels.back());
    } else {
        unsupported(s.line, "this statement");
    }
}

void CodeGen::jump_if_false(const Expr& condition, const std::string& target) {
    scalar_operand(condition);
    gen_expr(condition);
    emit("test rax, rax");
    emit("jz " + target);
}

void CodeGen::gen_loop_body(const Stmt& body, const std::string& brk, const std::string& cont) {
    break_labels.push_back(brk);
    continue_labels.push_back(cont);
    gen_stmt(body);
    continue_labels.pop_back();
    break_labels.pop_back();
}

// First all the comparisons, then all the bodies back to back, which gives fall-through for free.
void CodeGen::gen_switch(const SwitchStmt& s) {
    const Type subject = scalar_operand(*s.subject);
    const bool wide = common_arith(subject, subject).width == 64;
    const std::string end = new_label();
    std::string fallback = end;                      // where to go when nothing matches

    gen_expr(*s.subject);
    std::vector<std::string> case_labels;
    for (const auto& c : s.cases) {
        case_labels.push_back(new_label());
        if (!c.value) { fallback = case_labels.back(); continue; }
        emit("mov rcx, " + std::to_string(*sema.const_of(*c.value)));
        emit(wide ? "cmp rax, rcx" : "cmp eax, ecx");
        emit("je " + case_labels.back());
    }
    emit("jmp " + fallback);

    break_labels.push_back(end);
    for (size_t i = 0; i < s.cases.size(); ++i) {
        label(case_labels[i]);
        for (const auto& inner : s.cases[i].body) gen_stmt(*inner);
    }
    break_labels.pop_back();
    label(end);
}

// Every variable gets its own slot, rounded up to 8 bytes so all of them are aligned.
int CodeGen::layout_frame(const FuncInfo& info, uint32_t line) {
    slots.clear();
    int used = 0;
    for (const auto* list : {&info.params, &info.locals})
        for (const VarInfo* v : *list) {
            if (!v->type) unsupported(line, "an untyped variable");
            const uint64_t bytes = sema.size_of(*v->type) * v->count;
            used += static_cast<int>((bytes + 7) / 8 * 8);
            slots[v] = used;
        }
    return (used + 15) / 16 * 16;                    // keep rsp 16-byte aligned
}

std::string CodeGen::frame_address(const VarInfo& v, uint64_t plus) {
    return "[rbp - " + std::to_string(slots.at(&v) - static_cast<int>(plus)) + "]";
}

void CodeGen::load(const Type& t, const std::string& addr) {
    const int w = width_index(t);
    const std::string from = std::string(size_name[w]) + " " + addr;
    if (w < 2)       emit((is_signed_type(t) ? "movsx rax, " : "movzx eax, ") + from);
    else if (w == 2) emit((is_signed_type(t) ? "movsxd rax, " : "mov eax, ") + from);
    else             emit("mov rax, " + from);
}

void CodeGen::store(const Type& t, const std::string& addr) {
    static const char* reg[] = {"al", "ax", "eax", "rax"};
    const int w = width_index(t);
    emit(std::string("mov ") + size_name[w] + " " + addr + ", " + reg[w]);
}

int CodeGen::element_size(const Type& pointer) {
    return static_cast<int>(sema.size_of(pointer.pointee()));
}

// Where an assignable thing lives. Everything that writes, or takes '&', comes through here.
void CodeGen::gen_address(const Expr& e) {
    if (std::holds_alternative<identifier>(e.node)) {
        const VarInfo* v = sema.var_of(e);
        if (v && v->kind == VarInfo::Kind::Global)     emit("lea rax, [" + symbol(v->name) + "]");
        else if (v && slots.count(v))                  emit("lea rax, " + frame_address(*v));
        else unsupported(e.line, "this variable");
    } else if (auto* u = std::get_if<unary_expr>(&e.node); u && u->op == "*" && !u->postfix) {
        gen_expr(*u->operand);                         // the pointer's value is the address
    } else if (auto* i = std::get_if<index_expr>(&e.node)) {
        const Type base = scalar_operand(*i->array);   // arrays have already decayed
        gen_expr(*i->array);
        emit("push rax");
        gen_expr(*i->index);
        emit("imul rax, rax, " + std::to_string(element_size(base)));
        emit("pop rcx");
        emit("add rax, rcx");
    } else {
        unsupported(e.line, "the address of this expression");
    }
}

// NASM's backquoted strings understand C escapes, so the source text goes through as it is.
std::string CodeGen::add_string(const std::string& raw, uint64_t pad_to) {
    std::string text;
    for (char ch : raw) {
        if (ch == '`')       text += "\\`";
        else if (ch == '\n') text += "\\n";
        else                 text += ch;
    }
    const std::string name = "lit" + std::to_string(label_count++);   // user names start 'v_'
    data += name + ":\n    db `" + text + "`, 0\n";
    if (pad_to) data += "    times " + std::to_string(pad_to) + " - ($ - " + name + ") db 0\n";
    return name;
}

std::string CodeGen::static_value(const Expr& e) {
    if (auto v = sema.const_of(e)) return std::to_string(*v);
    if (auto* l = std::get_if<literal>(&e.node); l && l->k == literal::Kind::String)
        return add_string(l->raw_val);
    if (auto* u = std::get_if<unary_expr>(&e.node); u && u->op == "&") {
        const VarInfo* v = sema.var_of(*u->operand);
        if (v && v->kind == VarInfo::Kind::Global) return symbol(v->name);
    }
    if (std::holds_alternative<identifier>(e.node)) {  // a #define of one of the above
        const VarInfo* v = sema.var_of(e);
        if (v && v->kind == VarInfo::Kind::Const) {
            if (v->value) return std::to_string(*v->value);
            if (v->init) return static_value(*v->init);
        }
    }
    unsupported(e.line, "this initializer");
}

void CodeGen::gen_global(const VarDecl& d, uint32_t line) {
    const VarInfo& v = *sema.var_of(d);
    if (!v.type->is_scalar()) unsupported(line, "this global's type");
    const int w = width_index(*v.type);
    const std::string name = symbol(v.name), dir = data_name[w];

    std::vector<std::string> values;                 // worked out first: may add strings to 'data'
    const literal* text = nullptr;
    if (d.init) {
        if (auto* list = std::get_if<init_list_expr>(&d.init->node)) {
            for (const auto& el : list->elements) values.push_back(static_value(*el));
        } else if (v.is_array) {
            text = &std::get<literal>(d.init->node); // char s[N] = "..."
        } else {
            values.push_back(static_value(*d.init));
        }
    }

    if (!d.init) {                                   // zeroed at load, takes no room in the file
        bss += "    alignb 8\n" + name + ":\n    res" + dir.substr(1) + " " + std::to_string(v.count) + "\n";
        return;
    }
    data += "    align 8\n" + name + ":\n";
    if (text) {
        std::string escaped;
        for (char ch : text->raw_val) escaped += ch == '`' ? "\\`" : ch == '\n' ? "\\n" : std::string(1, ch);
        data += "    db `" + escaped + "`\n";
        data += "    times " + std::to_string(v.count) + " - ($ - " + name + ") db 0\n";
        return;
    }
    for (const auto& value : values) data += "    " + dir + " " + value + "\n";
    if (values.size() < v.count)                     // the rest is zero
        data += "    times " + std::to_string(v.count - values.size()) + " " + dir + " 0\n";
}

void CodeGen::gen_local(const VarDecl& d, uint32_t line) {
    const VarInfo& v = *sema.var_of(d);
    if (!v.type->is_scalar()) unsupported(line, "this variable type");
    if (!d.init) return;                             // the value is garbage, as in C
    const Type& t = *v.type;
    const uint64_t size = sema.size_of(t);

    if (!v.is_array) {
        gen_expr(*d.init);
        convert(t);
        store(t, frame_address(v));
    } else if (auto* list = std::get_if<init_list_expr>(&d.init->node)) {
        emit("lea rdi, " + frame_address(v));        // zero everything, then fill in
        emit("mov ecx, " + std::to_string(size * v.count));
        emit("xor eax, eax");
        emit("rep stosb");
        for (size_t i = 0; i < list->elements.size(); ++i) {
            gen_expr(*list->elements[i]);
            convert(t);
            store(t, frame_address(v, i * size));
        }
    } else {                                         // char s[N] = "..."
        const std::string source = add_string(std::get<literal>(d.init->node).raw_val, v.count);
        emit("lea rsi, [" + source + "]");
        emit("lea rdi, " + frame_address(v));
        emit("mov ecx, " + std::to_string(v.count));
        emit("rep movsb");
    }
}

// The rule everything relies on: rax holds the value, extended to all 64 bits as its type says.
void CodeGen::extend(const Type& t) {
    if (t.is_pointer()) return;                      // already 64 bits
    const bool is_signed = is_signed_type(t);
    if (t.width == 8)       emit(is_signed ? "movsx rax, al"   : "movzx eax, al");
    else if (t.width == 16) emit(is_signed ? "movsx rax, ax"   : "movzx eax, ax");
    else if (t.width == 32) emit(is_signed ? "movsxd rax, eax" : "mov eax, eax");
}

void CodeGen::convert(const Type& to) {
    if (!to.is_pointer() && (to.base == Type::Base::Bool || to.base == Type::Base::Bit)) {   // anything nonzero is 1
        emit("test rax, rax");
        emit("setne al");
        emit("movzx eax, al");
    } else {
        extend(to);
    }
}

Type CodeGen::scalar_operand(const Expr& e) {
    const Type* t = sema.type_of(e);
    if (!t || !t->is_scalar()) unsupported(e.line, "this operand type");
    return *t;
}

void CodeGen::gen_expr(const Expr& e) {
    // sizeof, then integer #defines: sema already knows their values
    if (auto v = sema.const_of(e)) { emit("mov rax, " + std::to_string(*v)); return; }
    if (std::holds_alternative<identifier>(e.node)) {
        const VarInfo* v = sema.var_of(e);
        if (v && v->kind == VarInfo::Kind::Const && v->value) {
            emit("mov rax, " + std::to_string(*v->value));
            return;
        }
        if (v && v->kind == VarInfo::Kind::Const && v->init) {
            gen_expr(*v->init);                      // a #define of a string or '&global'
        } else if (v && v->is_array) {
            gen_address(e);                          // an array's value is its address
        } else {
            const Type t = scalar_operand(e);
            gen_address(e);
            load(t, "[rax]");
        }
        return;
    }

    if (auto* l = std::get_if<literal>(&e.node); l && l->k == literal::Kind::Int) {
        emit("mov rax, " + l->raw_val);             // NASM reads 0x.. and 0b.. too
    } else if (l && l->k == literal::Kind::String) {
        emit("lea rax, [" + add_string(l->raw_val) + "]");
    } else if (std::holds_alternative<index_expr>(e.node)) {
        const Type t = scalar_operand(e);
        gen_address(e);
        load(t, "[rax]");
    } else if (auto* u = std::get_if<unary_expr>(&e.node)) {
        gen_unary(e, *u);
    } else if (auto* b = std::get_if<binary_expr>(&e.node)) {
        if (b->op == "&&" || b->op == "||") gen_logical(*b);
        else gen_binary(e, *b);
    } else if (auto* as = std::get_if<assign_expr>(&e.node)) {
        gen_assign(*as, e.line);
    } else if (auto* c = std::get_if<call_expr>(&e.node)) {
        gen_call(*c, e.line);
    } else {
        unsupported(e.line, "this expression");
    }
}

void CodeGen::gen_unary(const Expr& e, const unary_expr& u) {
    if (u.op == "&") {
        const VarInfo* v = sema.var_of(*u.operand);
        if (v && v->is_array) unsupported(e.line, "'&' on a whole array");
        gen_address(*u.operand);
        return;
    }
    if (u.op == "*") {
        const Type t = scalar_operand(e);
        gen_address(e);
        load(t, "[rax]");
        return;
    }
    if (u.op == "++" || u.op == "--") {
        const Type t = scalar_operand(*u.operand);
        const int step = t.is_pointer() ? element_size(t) : 1;
        gen_address(*u.operand);
        emit("mov rcx, rax");                        // rcx = address
        load(t, "[rcx]");
        if (u.postfix) emit("mov rdx, rax");         // the value before the change
        emit((u.op == "++" ? "add rax, " : "sub rax, ") + std::to_string(step));
        convert(t);
        store(t, "[rcx]");
        if (u.postfix) emit("mov rax, rdx");
        return;
    }
    const Type t = scalar_operand(*u.operand);
    gen_expr(*u.operand);

    if (u.op == "!") {
        emit("test rax, rax");
        emit("sete al");
        emit("movzx eax, al");
        return;
    }
    const Type result = common_arith(t, t);          // small types become int32
    const std::string reg = result.width == 64 ? "rax" : "eax";
    emit((u.op == "-" ? "neg " : "not ") + reg);
    extend(result);
}

void CodeGen::gen_logical(const binary_expr& b) {
    const bool is_and = b.op == "&&";
    const std::string shortcut = new_label(), done = new_label();
    const std::string jump = is_and ? "jz " : "jnz ";

    scalar_operand(*b.left);
    scalar_operand(*b.right);
    gen_expr(*b.left);
    emit("test rax, rax");
    emit(jump + shortcut);                           // the left side already decides
    gen_expr(*b.right);
    emit("test rax, rax");
    emit(jump + shortcut);
    emit(is_and ? "mov eax, 1" : "xor eax, eax");
    emit("jmp " + done);
    label(shortcut);
    emit(is_and ? "xor eax, eax" : "mov eax, 1");
    label(done);
}

void CodeGen::gen_binary(const Expr& e, const binary_expr& b) {
    const Type lt = scalar_operand(*b.left), rt = scalar_operand(*b.right);

    gen_expr(*b.left);
    emit("push rax");
    gen_expr(*b.right);
    emit("mov rcx, rax");
    emit("pop rax");                                 // rax = left, rcx = right
    apply(b.op, lt, rt, e.line);
}

void CodeGen::gen_assign(const assign_expr& a, uint32_t line) {
    const Type target = scalar_operand(*a.target);
    const Type value = scalar_operand(*a.value);
    gen_address(*a.target);
    emit("push rax");
    gen_expr(*a.value);
    if (a.op != "=") {                               // "+=", "-=", "*=", "/="
        emit("mov rcx, rax");
        emit("mov rax, [rsp]");                      // the target's address
        load(target, "[rax]");
        apply(a.op.substr(0, a.op.size() - 1), target, value, line);
    }
    convert(target);
    emit("pop rcx");
    store(target, "[rcx]");                          // rax is also the expression's value
}

void CodeGen::apply(const std::string& op, const Type& lt, const Type& rt, uint32_t line) {
    const bool pointers = lt.is_pointer() || rt.is_pointer();
    if (pointers && (op == "+" || op == "-")) {      // offsets count elements, not bytes
        if (lt.is_pointer() && rt.is_pointer()) {    // p - q
            emit("sub rax, rcx");
            emit("mov rcx, " + std::to_string(element_size(lt)));
            emit("cqo");
            emit("idiv rcx");
            return;
        }
        const Type& p = lt.is_pointer() ? lt : rt;
        const std::string offset = lt.is_pointer() ? "rcx" : "rax";
        emit("imul " + offset + ", " + offset + ", " + std::to_string(element_size(p)));
        emit(op == "+" ? "add rax, rcx" : "sub rax, rcx");
        return;
    }
    const bool shift = op == "<<" || op == ">>";

    // The type the operation is done in. A comparison's result is bool, its operands aren't.
    const Type t = pointers ? int_type(64, false)    // comparing addresses
                 : shift ? common_arith(lt, lt) : common_arith(lt, rt);
    const bool wide = t.width == 64;
    const bool is_unsigned = t.base == Type::Base::UInt;
    const std::string a = wide ? "rax" : "eax";
    const std::string c = wide ? "rcx" : "ecx";
    const std::string d = wide ? "rdx" : "edx";

    std::string set;                                 // the setCC of a comparison
    if (op == "==")      set = "sete";
    else if (op == "!=") set = "setne";
    else if (op == "<")  set = is_unsigned ? "setb"  : "setl";
    else if (op == ">")  set = is_unsigned ? "seta"  : "setg";
    else if (op == "<=") set = is_unsigned ? "setbe" : "setle";
    else if (op == ">=") set = is_unsigned ? "setae" : "setge";
    if (!set.empty()) {
        emit("cmp " + a + ", " + c);
        emit(set + " al");
        emit("movzx eax, al");
        return;
    }

    if (op == "+")      emit("add " + a + ", " + c);
    else if (op == "-") emit("sub " + a + ", " + c);
    else if (op == "*") emit("imul " + a + ", " + c);
    else if (op == "&") emit("and " + a + ", " + c);
    else if (op == "|") emit("or "  + a + ", " + c);
    else if (op == "^") emit("xor " + a + ", " + c);
    else if (op == "<<") emit("shl " + a + ", cl");
    else if (op == ">>") emit((is_unsigned ? "shr " : "sar ") + a + ", cl");
    else if (op == "/" || op == "%") {
        if (is_unsigned) {                           // the dividend is rdx:rax
            emit("xor edx, edx");
            emit("div " + c);
        } else {
            emit(wide ? "cqo" : "cdq");
            emit("idiv " + c);
        }
        if (op == "%") emit("mov " + a + ", " + d);
    } else {
        unsupported(line, "'" + op + "'");
    }
    extend(t);
}

void CodeGen::gen_call(const call_expr& c, uint32_t) {
    const FuncSymbol& fn = sema.symbols().functions.at(c.callee.name);
    if (fn.kind == FuncSymbol::Kind::Asm) {         // no arguments, no value (sema checks both)
        emit("call " + symbol(c.callee.name));
        return;
    }
    const FuncInfo& info = *sema.info_of(*fn.c_decl);

    // Push every argument first, then pop: a call inside an argument can't clobber the others.
    for (size_t i = 0; i < c.args.size(); ++i) {
        scalar_operand(*c.args[i]);
        gen_expr(*c.args[i]);
        if (i < info.params.size()) convert(*info.params[i]->type);   // '...' values go as they are
        emit("push rax");
    }
    for (size_t i = c.args.size(); i-- > 0;) emit(std::string("pop ") + arg_regs[3][i]);
    emit("call " + symbol(c.callee.name));
}

// ------------------------------------------------------------ asm

void CodeGen::gen_asm_function(const AsmFDecl& f) {
    slots.clear();
    label(symbol(f.name.name));
    for (const auto& s : f.body) gen_asm(s.node, s.line);

    // Like a C void function, reaching the end returns.
    bool closed = false;
    if (!f.body.empty()) {
        const asm_stmt_variant& last = f.body.back().node;
        auto* i = std::get_if<AsmInstruction>(&last);
        closed = std::holds_alternative<AsmReturnStmt>(last) || std::holds_alternative<AsmEnd>(last)
                 || (i && (i->mnemonic == "ret" || i->mnemonic == "jmp"));
    }
    if (!closed) emit("ret");
}

void CodeGen::gen_asm(const asm_stmt_variant& s, uint32_t line) {
    if (auto* l = std::get_if<AsmLabel>(&s)) {
        label(l->name.name);                         // ".x" is a NASM local label too
    } else if (auto* c = std::get_if<AsmCallStmt>(&s)) {
        const std::string& n = c->label.name;
        emit("call " + (n[0] == '.' ? n : symbol(n)));
    } else if (auto* i = std::get_if<AsmInstruction>(&s)) {
        gen_instruction(*i, line);
    } else {
        emit("ret");                                 // 'return' and 'end'
    }
}

void CodeGen::gen_instruction(const AsmInstruction& i, uint32_t line) {
    std::string mnemonic = i.mnemonic, operands;
    for (size_t k = 0; k < i.operands.size(); ++k) {
        AsmText op = asm_operand_text(i.operands[k], i.mnemonic != "lea", line);
        if (op.is_address && i.mnemonic == "mov") {  // an array or string: compute it first
            if (std::holds_alternative<RegisterOperand>(i.operands[0])) {
                mnemonic = "lea";
            } else {
                emit("lea r10, " + op.text);
                op.text = "r10";
            }
        }
        operands += (k ? ", " : " ") + op.text;
    }
    emit(mnemonic + operands);
}

CodeGen::AsmText CodeGen::asm_operand_text(const asm_operand& o, bool sized, uint32_t line) {
    if (auto* r = std::get_if<RegisterOperand>(&o))  return {r->name};
    if (auto* i = std::get_if<ImmediateOperand>(&o)) return {std::to_string(i->value)};
    if (auto* l = std::get_if<LabelOperand>(&o))     return {l->name.name};
    if (auto* m = std::get_if<MemoryOperand>(&o)) {
        std::string text = "[" + m->base.name;
        if (m->offset) {
            const auto v = sema.const_of(*m->offset);
            if (!v) unsupported(line, "this offset");
            text += " + (" + std::to_string(*v) + ")";
        }
        return {text + "]"};
    }
    return asm_expr_text(*std::get<ExprOperand>(o).value, sized);
}

std::string CodeGen::variable_place(const VarInfo& v) {
    if (v.kind == VarInfo::Kind::Global) return "[" + symbol(v.name) + "]";
    if (!slots.count(&v)) unsupported(v.line, "this variable in asm");
    return frame_address(v);
}

// A C expression used as an operand: a constant, a variable or '*variable'.
CodeGen::AsmText CodeGen::asm_expr_text(const Expr& e, bool sized) {
    if (auto v = sema.const_of(e)) return {std::to_string(*v)};
    auto memory = [&](const Type& t, const std::string& place) {
        return AsmText{(sized ? std::string(size_name[width_index(t)]) + " " : "") + place};
    };

    if (auto* l = std::get_if<literal>(&e.node); l && l->k == literal::Kind::String)
        return {"[" + add_string(l->raw_val) + "]", true};

    if (std::holds_alternative<identifier>(e.node)) {
        const VarInfo& v = *sema.var_of(e);
        if (v.kind == VarInfo::Kind::Const) return asm_expr_text(*v.init, sized);
        if (v.is_array) return {variable_place(v), true};
        return memory(*v.type, variable_place(v));
    }
    if (auto* u = std::get_if<unary_expr>(&e.node)) {
        const VarInfo& v = *sema.var_of(*u->operand);
        if (u->op == "&") return {variable_place(v), true};      // through a #define
        const Type t = *sema.type_of(e);
        if (v.is_array) return memory(t, variable_place(v));     // first element
        emit("mov r11, qword " + variable_place(v));             // r11 is the compiler's
        return memory(t, "[r11]");
    }
    unsupported(e.line, "this asm operand");
}