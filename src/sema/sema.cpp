#include "sema.h"
#include "types.h"
#include <algorithm>
#include <unordered_set>
#include <variant>
#include "ast/overloaded.h"
#include <functional>
#include "ast/asm_info.h"
#include <cstdint>
#include <cctype>

// ------------------------------------------------------------ helpers

static std::optional<int64_t> parse_int_literal(const std::string& s) {
    try {
        int base = 10;
        std::string digits = s;
        if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; digits = s.substr(2); }
        else if (s.size() > 2 && s[0] == '0' && (s[1] == 'b' || s[1] == 'B')) { base = 2; digits = s.substr(2); }
        size_t pos = 0;
        unsigned long long v = std::stoull(digits, &pos, base);
        if (pos != digits.size()) return std::nullopt;
        return static_cast<int64_t>(v);          // values >= 2^63 wrap negative; typed uint64 below
    } catch (...) {
        return std::nullopt;
    }
}

static bool fits(int64_t v, const Type& t) {
    if (t.width >= 64) return true;
    switch (t.base) {
        case Type::Base::Bit:
        case Type::Base::Bool: return v == 0 || v == 1;
        case Type::Base::Int:  return v >= -(int64_t(1) << (t.width - 1)) && v < (int64_t(1) << (t.width - 1));
        case Type::Base::UInt: return v >= 0 && v < (int64_t(1) << t.width);
        case Type::Base::Char: return v >= -128 && v <= 255;
        default:               return true;
    }
}

Sema::Sema(const Program& p) : program(p) {}

void Sema::error(uint32_t line, std::string msg) {
    errors_.push_back({line, std::move(msg)});
}

bool Sema::declare_name(const std::string& name, uint32_t line) {
    auto [it, inserted] = names_.emplace(name, line);
    if (!inserted)
        error(line, "'" + name + "' is already declared (first on line " + std::to_string(it->second) + ")");
    return inserted;
}

void Sema::analyze() {
    collect();
    check_signatures();
    resolve();   // pass 2
    // check_types(); // pass 3
}

void Sema::collect_config(const ConfigDirective& c, uint32_t line) {
    static const std::unordered_set<std::string> known = {"priv", "dec_skip", "mem_default"};
    if (!known.count(c.key)) { error(line, "Unknown #config key '" + c.key + "'"); return; }
    if (c.key == "dec_skip" && c.value != "true" && c.value != "false")
        error(line, "#config dec_skip expects 'true' or 'false'");
    sym.config[c.key] = c.value;
}

void Sema::check_class_members(const ClassDecl& c, uint32_t line) {
    std::unordered_set<std::string> seen;
    for (const auto& sec : c.sections)
        for (const auto& m : sec.members) {
            std::string name = std::visit(overloaded{
                [](const FieldDecl& f)  { return f.name; },
                [](const CFuncDecl& f)  { return f.name.name; },
                [](const AsmFDecl& f)   { return f.name.name; },
            }, m);
            if (!seen.insert(name).second)
                error(line, "Duplicate member '" + name + "' in '" + c.name.name + "'");
        }
}

void Sema::collect() {
    enum class Sec { None, Data, Text, Bad };      // Bad = unknown name, already reported
    Sec sec = Sec::None;
    bool seen_text = false;
    int entry_count = 0;

    auto where = [&]() -> std::string {
        return sec == Sec::None ? "before any section"
             : sec == Sec::Data ? "in .data" : "in .text";
    };
    auto require_text = [&](const std::string& what, uint32_t line) {
        if (sec == Sec::Text || sec == Sec::Bad) return;   // Bad: don't pile on errors
        error(line, what + " is not allowed " + where() + "; it belongs in 'section .text:'");
    };
    auto require_data = [&](const std::string& what, uint32_t line) {
        if (sec == Sec::Data || sec == Sec::Bad) return;
        error(line, what + " is not allowed " + where() + "; it belongs in 'section .data:'");
    };

    for (const auto& item : program.items) {
        const uint32_t line = item.line;
        std::visit(overloaded{
            [&](const SectionDecl& n) {
                if (n.name.name == "text")      { sec = Sec::Text; seen_text = true; }
                else if (n.name.name == "data") { sec = Sec::Data; }
                else {
                    sec = Sec::Bad;
                    error(line, "Unknown section '." + n.name.name + "'");
                }
            },

            // directives: allowed anywhere
            [&](const IncludeDirective&) {},
            [&](const ConfigDirective& n) { collect_config(n, line); },
            [&](const DefineDirective& n) {
                if (declare_name(n.name.name, line)) sym.defines[n.name.name] = {&n, line};
            },
            [&](const InitDirective& n) { init_calls_.push_back({n.argument, line}); },

            // data: .data only
            [&](const VarDecl& n) {
                require_data("a variable", line);
                if (declare_name(n.name, line)) sym.globals[n.name] = {&n, line};
            },

            // code: .text only
            [&](const AsmFDecl& n) {
                require_text("a function", line);
                if (!declare_name(n.name.name, line)) return;
                FuncSymbol f;
                f.kind = FuncSymbol::Kind::Asm;
                f.asm_decl = &n; f.line = line; f.skipped = n.skipped;
                sym.functions[n.name.name] = f;
            },
            [&](const CFuncDecl& n) {
                require_text("a function", line);
                if (!declare_name(n.name.name, line)) return;
                FuncSymbol f;
                f.kind = FuncSymbol::Kind::C;
                f.c_decl = &n; f.line = line;
                f.skipped = std::find(n.modifiers.begin(), n.modifiers.end(), FuncModifier::Dec)
                            != n.modifiers.end();
                sym.functions[n.name.name] = f;
            },
            [&](const CallStmt&) { require_text("a top-level call", line); },
            [&](const ClassDecl& n) {
                require_text("a class", line);
                if (declare_name(n.name.name, line)) sym.classes[n.name.name] = {&n, line};
                check_class_members(n, line);
            },
            [&](const Entry&) {
                require_text("'_start:'", line);
                if (++entry_count > 1) error(line, "Duplicate '_start:'");
            },
        }, item.node);
    }

    if (!seen_text)       error(0, "No 'section .text:' found");
    if (entry_count == 0) error(0, "No '_start:' entry point");
}

std::optional<Type> Sema::resolve_type(const TypeRef& r, uint32_t line, bool report) {
    Type t;
    if (auto b = builtin_type(r.name)) {
        t = *b;
    } else if (auto it = sym.classes.find(r.name); it != sym.classes.end()) {
        t.base = Type::Base::Class;
        t.cls = it->second.decl;
    } else {
        if (report) error(line, "Unknown type '" + r.name + "'");
        return std::nullopt;
    }
    t.pointer_depth = r.pointer_depth;
    if (report && t.base == Type::Base::Float)
        error(line, "'float' is not supported yet");
    if (report && t.base == Type::Base::Bit && t.is_pointer())
        error(line, "Pointers to 'bit' are not supported yet");
    return t;
}
// ------------------------------------------------------------ scopes

void Sema::push_scope() { scopes_.emplace_back(); }
void Sema::pop_scope()  { scopes_.pop_back(); }

VarInfo& Sema::new_var(VarInfo::Kind kind, const std::string& name, std::optional<Type> type, uint32_t line) {
    VarInfo v;
    v.kind = kind; v.name = name; v.type = type; v.line = line;
    var_store_.push_back(std::move(v));
    return var_store_.back();
}

void Sema::set_array(VarInfo& v, const Expr* array_size) {
    if (!array_size) return;
    v.is_array = true;
    std::string why;
    auto n = eval_const(*array_size, why);
    if (n && *n > 0) v.count = static_cast<uint64_t>(*n);       // a bad size is reported elsewhere
}

VarInfo* Sema::declare_local(VarInfo::Kind kind, const std::string& name, std::optional<Type> t,
                             const Expr* array_size, uint32_t line) {
    VarInfo& v = new_var(kind, name, t, line);
    set_array(v, array_size);
    auto [it, inserted] = scopes_.back().emplace(name, &v);
    if (!inserted) {
        error(line, "'" + name + "' is already declared in this scope (line "
                    + std::to_string(it->second->line) + ")");
    } else if (cur_info_) {
        (kind == VarInfo::Kind::Param ? cur_info_->params : cur_info_->locals).push_back(&v);
    }
    return &v;
}

// ------------------------------------------------------------ expressions

std::optional<Type> Sema::resolve_expr(const expr_p& e) {
    if (!e) return std::nullopt;
    return resolve_expr(*e);
}

std::optional<Type> Sema::resolve_expr(const Expr& e) {
    auto t = type_node(e);
    if (t) expr_types_[&e] = *t;
    return t;
}

std::optional<Type> Sema::type_node(const Expr& e) {
    const uint32_t line = e.line;
    return std::visit(overloaded{
        [&](const literal& n) -> std::optional<Type> {
            switch (n.k) {
                case literal::Kind::Int: {
                    auto v = parse_int_literal(n.raw_val);
                    if (!v) {
                        error(line, "Invalid or too large integer literal '" + n.raw_val + "'");
                        return std::nullopt;
                    }
                    if (*v < 0)          return int_type(64, false);    // >= 2^63
                    if (*v <= INT32_MAX) return int_type(32, true);
                    return int_type(64, true);
                }
                case literal::Kind::Float:
                    error(line, "Floating-point numbers are not supported yet");
                    return std::nullopt;
                case literal::Kind::String: {
                    Type t; t.base = Type::Base::Char; t.width = 8; t.pointer_depth = 1;
                    return t;
                }
            }
            return std::nullopt;
        },
        [&](const identifier& n) -> std::optional<Type> {
            const VarInfo* v = lookup(n.name);
            if (!v) {
                error(line, "Undeclared identifier '" + n.name + "'");
                return std::nullopt;
            }
            refs_[&e] = v;
            auto t = v->type;
            if (t && v->is_array) ++t->pointer_depth;                    // arrays decay to pointers
            return t;
        },
        [&](const binary_expr& n) -> std::optional<Type> {
            auto l = resolve_value(n.left);
            auto r = resolve_value(n.right);
            if (!l || !r) return std::nullopt;
            return binary_result(n.op, *l, *r, line);
        },
        [&](const unary_expr& n) -> std::optional<Type> {
            auto t = resolve_value(n.operand);
            if (!t) return std::nullopt;
            auto bad = [&]() -> std::optional<Type> {
                error(line, "Invalid operand to '" + n.op + "': '" + t->str() + "'");
                return std::nullopt;
            };
            if (n.op == "!") return t->is_scalar() ? std::optional<Type>(bool_type()) : bad();
            if (n.op == "-") return t->is_arith()  ? std::optional<Type>(common_arith(*t, *t)) : bad();
            if (n.op == "~") return t->is_integer() ? std::optional<Type>(common_arith(*t, *t)) : bad();
            if (n.op == "*") {
                if (!t->is_pointer()) {
                    error(line, "Can't dereference non-pointer '" + t->str() + "'");
                    return std::nullopt;
                }
                if (t->is_void_ptr()) {
                    error(line, "Can't dereference 'void*'");
                    return std::nullopt;
                }
                return t->pointee();
            }
            if (n.op == "&") {
                if (!check_lvalue(*n.operand, line, "take the address of", true)) return std::nullopt;
                if (t->base == Type::Base::Bit && !t->is_pointer()) {
                    error(line, "Can't take the address of a 'bit' yet");
                    return std::nullopt;
                }
                return t->pointer_to();
            }
            // "++" and "--"
            if (!check_lvalue(*n.operand, line, "modify", false)) return std::nullopt;
            if (!(t->is_arith() || (t->is_pointer() && !t->is_void_ptr()))) return bad();
            return *t;
        },
        [&](const assign_expr& n) -> std::optional<Type> {
            auto tt = resolve_value(n.target);
            auto vt = resolve_value(n.value);
            if (!check_lvalue(*n.target, line, "assign to", false)) return std::nullopt;
            if (!tt || !vt) return tt;
            if (n.op == "=") {
                check_convert(*vt, *tt, n.value.get(), line);
            } else {                                        // "+=", "-=", "*=", "/="
                std::string base_op = n.op.substr(0, n.op.size() - 1);
                binary_result(base_op, *tt, *vt, line);
            }
            return tt;
        },
        [&](const index_expr& n) -> std::optional<Type> {
            auto at = resolve_value(n.array);
            auto it = resolve_value(n.index);
            if (it && !it->is_integer())
                error(line, "Array index must be an integer, not '" + it->str() + "'");
            if (!at) return std::nullopt;
            if (!at->is_pointer()) {
                error(line, "Can't index a value of type '" + at->str() + "'");
                return std::nullopt;
            }
            if (at->is_void_ptr()) {
                error(line, "Can't index 'void*'");
                return std::nullopt;
            }
            return at->pointee();
        },
        [&](const call_expr& n) -> std::optional<Type> { return resolve_call(n, line); },
        [&](const sizeof_expr& n) -> std::optional<Type> {
            auto t = resolve_type(n.type_name, line);
            if (!t) return std::nullopt;
            if (t->is_void()) {
                error(line, "sizeof(void) is meaningless");
                return std::nullopt;
            }
            consts_[&e] = static_cast<int64_t>(size_of(*t));
            return int_type(64, false);
        },
        [&](const suffix_expr& n) -> std::optional<Type> {
            auto bt = resolve_value(n.base);
            if (!bt) return std::nullopt;
            Type obj = *bt;
            if (obj.pointer_depth == 1) obj.pointer_depth = 0;           // '.' also works through one pointer
            if (!obj.is_class()) {
                error(line, "'" + bt->str() + "' has no members");
                return std::nullopt;
            }
            std::unordered_set<const ClassDecl*> seen;
            auto hit = find_field(*obj.cls, n.suffix.name, seen);
            if (!hit) {
                error(line, "'" + obj.str() + "' has no member '" + n.suffix.name + "'");
                return std::nullopt;
            }
            if (hit->vis == Visibility::Private && cur_class_ != hit->owner) {
                error(line, "'" + n.suffix.name + "' is private in '" + hit->owner->name.name + "'");
                return std::nullopt;
            }
            auto ft = resolve_type(hit->field->type, line, false);
            if (!ft) return std::nullopt;
            MemberInfo m;
            m.field = hit->field; m.owner = hit->owner; m.type = *ft;
            m.offset = hit->offset; m.bit_offset = hit->bit_offset;
            if (hit->field->array_size) {
                m.is_array = true;
                std::string why;
                auto count = eval_const(*hit->field->array_size, why);
                if (count && *count > 0) m.count = static_cast<uint64_t>(*count);
                ++ft->pointer_depth;
            }
            members_[&e] = m;
            return ft;
        },
        [&](const init_list_expr& n) -> std::optional<Type> {
            for (const auto& el : n.elements) resolve_value(el);   // list-level checks: step 3b
            return std::nullopt;
        },
    }, e.node);
}

std::optional<Type> Sema::resolve_call(const call_expr& c, uint32_t line) {
    std::vector<std::optional<Type>> arg_types;
    for (const auto& a : c.args) arg_types.push_back(resolve_value(a));

    const std::string& name = c.callee.name;
    if (name.find('.') != std::string::npos) {
        error(line, "Method calls ('" + name + "') are not supported yet");
        return std::nullopt;
    }

    auto it = sym.functions.find(name);
    if (it == sym.functions.end()) {
        if (names_.count(name)) error(line, "'" + name + "' is not a function");
        else                    error(line, "Undeclared function '" + name + "'");
        return std::nullopt;
    }

    const FuncSymbol& f = it->second;
    if (f.kind == FuncSymbol::Kind::Asm) {
        if (!c.args.empty())
            error(line, "'" + name + "' is an asm function and takes no arguments");
        return std::nullopt;                                  // result lives in a register: untyped
    }

    const CFuncDecl& decl = *f.c_decl;
    const size_t fixed = decl.params.size();
    if (decl.variadic ? (c.args.size() < fixed || c.args.size() > 6) : c.args.size() != fixed) {
        error(line, "'" + name + "' expects " + (decl.variadic ? std::to_string(fixed) + " to 6"
                                                               : std::to_string(fixed))
                    + " argument(s), got " + std::to_string(c.args.size()));
    } else {
        for (size_t i = 0; i < c.args.size(); ++i) {
            if (i >= fixed) {                                  // a '...' argument
                if (arg_types[i] && !arg_types[i]->is_scalar())
                    error(line, "Argument " + std::to_string(i + 1) + " of '" + name
                                + "' must be a number or a pointer");
                continue;
            }
            auto pt = resolve_type(decl.params[i].type, line, false);
            if (pt && !pt->is_class() && arg_types[i])
                check_convert(*arg_types[i], *pt, c.args[i].get(), line,
                              "argument " + std::to_string(i + 1) + " of '" + name + "'");
        }
    }
    return resolve_type(decl.return_type, line, false);
}

// ------------------------------------------------------------ statements

void Sema::resolve_stmt(const stmt_p& s) { if (s) resolve_stmt(*s); }

void Sema::resolve_scoped(const stmt_p& s) {
    push_scope();
    resolve_stmt(s);
    pop_scope();
}

void Sema::check_condition(const expr_p& e, const char* what) {
    auto t = resolve_value(e);
    if (t && !t->is_scalar())
        error(e->line, std::string(what) + " must be a number or a pointer, not '" + t->str() + "'");
}

void Sema::resolve_stmt(const Stmt& s) {
    const uint32_t line = s.line;
    std::visit(overloaded{
        [&](const BlockStmt& n) {
            push_scope();
            for (const auto& c : n.statements) resolve_stmt(c);
            pop_scope();
        },
        [&](const VarDecl& n) {
            auto t = check_var_type(n.type, n.name, line);
            check_declaration(t, n.name, n.array_size, n.init, false);   // before declaring: 'int32 x = x;' fails
            decls_[&n] = declare_local(VarInfo::Kind::Local, n.name, t, n.array_size.get(), line);
        },
        [&](const IfStmt& n) {
            check_condition(n.condition, "An 'if' condition");
            resolve_scoped(n.then_b);
            resolve_scoped(n.else_b);
        },
        [&](const ForStmt& n) {
            push_scope();                       // covers 'for (int32 i = 0; ...)'
            resolve_stmt(n.init);
            check_condition(n.condition, "A 'for' condition");
            resolve_stmt(n.update);
            ++loop_depth_;
            resolve_scoped(n.body);
            --loop_depth_;
            pop_scope();
        },
        [&](const WhileStmt& n) {
            check_condition(n.condition, "A 'while' condition");
            ++loop_depth_;
            resolve_scoped(n.body);
            --loop_depth_;
        },
        [&](const DoWhileStmt& n) {
            ++loop_depth_;
            resolve_scoped(n.body);
            --loop_depth_;
            check_condition(n.condition, "A 'do-while' condition");
        },
        [&](const SwitchStmt& n) {
            auto st = resolve_value(n.subject);
            if (st && !st->is_integer())
                error(line, "The switch subject must be an integer, not '" + st->str() + "'");

            ++switch_depth_;
            push_scope();                       // one scope for the whole switch body, like C
            std::unordered_set<int64_t> seen_values;
            bool seen_default = false;
            for (const auto& c : n.cases) {
                if (c.value) {
                    auto vt = resolve_value(c.value);
                    if (vt && !vt->is_integer()) {
                        error(c.value->line, "A case value must be an integer, not '" + vt->str() + "'");
                    } else if (vt) {
                        if (auto v = require_const(*c.value, "A case value")) {
                            consts_[c.value.get()] = *v;
                            if (!seen_values.insert(*v).second)
                                error(c.value->line, "Duplicate case value " + std::to_string(*v));
                        }
                    }
                } else if (seen_default) {
                    error(line, "Multiple 'default' labels in one switch");
                } else {
                    seen_default = true;
                }
                for (const auto& b : c.body) resolve_stmt(b);
            }
            pop_scope();
            --switch_depth_;
        },
        [&](const BreakStmt&) {
            if (loop_depth_ == 0 && switch_depth_ == 0)
                error(line, "'break' outside of a loop or switch");
        },
        [&](const ContinueStmt&) {
            if (loop_depth_ == 0)
                error(line, "'continue' outside of a loop");
        },
        [&](const ReturnStmt& n) {
            auto vt = resolve_value(n.val);
            if (!cur_ret_) return;                              // unknown return type: already reported
            if (cur_ret_->is_class()) return;                   // already reported at the signature
            if (n.val) {
                if (cur_ret_->is_void())
                    error(line, "The void function '" + cur_func_ + "' can't return a value");
                else if (vt)
                    check_convert(*vt, *cur_ret_, n.val.get(), line, "return");
            } else if (!cur_ret_->is_void()) {
                error(line, "The function '" + cur_func_ + "' must return a value");
            }
        },
        [&](const ExprStmt& n)       { resolve_expr(n.expr); },
        [&](const CInlineAsmStmt& n) { resolve_asm_stmt(n.stmt, line); },
    }, s.node);
}

// ------------------------------------------------------------ functions and top level

void Sema::resolve_c_function(const CFuncDecl& f, uint32_t line) {
    auto saved_ret = cur_ret_;
    auto saved_func = cur_func_;
    cur_ret_ = resolve_type(f.return_type, line, false);
    cur_func_ = f.name.name;

    FuncInfo* saved_info = cur_info_;
    cur_info_ = &funcs_[&f];
    cur_info_->return_type = cur_ret_;

    labels_.clear();
    for (const auto& s : f.body.statements)
        if (s) collect_inline_labels(*s);

    push_scope();
    for (const auto& p : f.params)
        declare_local(VarInfo::Kind::Param, p.name.name, resolve_type(p.type, line, false), nullptr, line);
    if (f.variadic && f.params.size() < 6) {                   // 'va[i]' = the i-th extra argument
        VarInfo* va = declare_local(VarInfo::Kind::Local, "va", int_type(64, true), nullptr, line);
        va->is_array = true;
        va->count = 6 - f.params.size();
    }
    for (const auto& s : f.body.statements) resolve_stmt(s);
    pop_scope();
    labels_.clear();

    cur_ret_ = saved_ret;
    cur_func_ = saved_func;
    cur_info_ = saved_info;
}

// Every global gets its VarInfo up front, so uses can come before the '#let'.
void Sema::declare_globals() {
    for (const auto& item : program.items) {
        auto* d = std::get_if<VarDecl>(&item.node);
        if (!d) continue;
        auto it = sym.globals.find(d->name);
        if (it == sym.globals.end() || it->second.decl != d) continue;    // a name clash: already reported
        VarInfo& v = new_var(VarInfo::Kind::Global, d->name, resolve_type(d->type, item.line, false), item.line);
        set_array(v, d->array_size.get());
        global_vars_[d->name] = &v;
        decls_[d] = &v;
    }
}

void Sema::resolve() {
    check_inheritance();
    check_layouts();
    declare_globals();

    for (const auto& i : init_calls_) {
        auto it = sym.functions.find(i.name);
        if (it == sym.functions.end())
            error(i.line, "#init refers to unknown function '" + i.name + "'");
        else if (it->second.kind == FuncSymbol::Kind::C && !it->second.c_decl->params.empty())
            error(i.line, "#init function '" + i.name + "' can't take parameters");
    }

    for (const auto& item : program.items) {
        const uint32_t line = item.line;
        std::visit(overloaded{
            [&](const SectionDecl&)       {},
            [&](const IncludeDirective&)  {},
            [&](const ConfigDirective&)   {},
            [&](const InitDirective&)     {},
            [&](const Entry&)             {},
            [&](const DefineDirective& n) {
                auto it = sym.defines.find(n.name.name);
                if (it != sym.defines.end() && it->second.decl == &n) define_type(n.name.name);
                else resolve_expr(n.value);          // a duplicate define: still check its body
            },
            [&](const VarDecl& n) {
                check_declaration(resolve_type(n.type, line, false), n.name, n.array_size, n.init, true);
            },
            [&](const AsmFDecl& n)        { resolve_asm_function(n); },
            [&](const CFuncDecl& n)       { resolve_c_function(n, line); },
            [&](const CallStmt& n)        { resolve_call(n.call, line); },
            [&](const ClassDecl& n)       { resolve_class(n, line); },
        }, item.node);
    }
}

std::optional<Type> Sema::check_var_type(const TypeRef& r, const std::string& what, uint32_t line) {
    auto t = resolve_type(r, line);
    if (t && t->is_void())
        error(line, "'" + what + "' can't have type void");
    return t;
}

void Sema::check_func_sig(const CFuncDecl& f, uint32_t line) {
    auto ret = resolve_type(f.return_type, line);             // void is allowed here
    if (ret && ret->is_class())
        error(line, "'" + f.name.name + "' can't return a class by value yet; return a pointer");
    for (const auto& p : f.params) {
        auto t = check_var_type(p.type, p.name.name, line);
        if (t && t->is_class())
            error(line, "Parameter '" + p.name.name + "' can't be a class by value yet; use a pointer");
    }
    if (f.params.size() > 6)
        error(line, "'" + f.name.name + "' has " + std::to_string(f.params.size())
                    + " parameters; at most 6 are supported");
}

void Sema::check_signatures() {
    // Iterate the program (not the hash maps) so errors come out in source order.
    for (const auto& item : program.items) {
        const uint32_t line = item.line;
        std::visit(overloaded{
            [&](const VarDecl& n)   { check_var_type(n.type, n.name, line); },
            [&](const CFuncDecl& n) { check_func_sig(n, line); },
            [&](const ClassDecl& n) {
                for (const auto& sec : n.sections)
                    for (const auto& m : sec.members) {
                        if (auto* f = std::get_if<FieldDecl>(&m))  check_var_type(f->type, f->name, line);
                        if (auto* f = std::get_if<CFuncDecl>(&m))  check_func_sig(*f, line);
                    }
            },
            [&](const auto&) {},
        }, item.node);
    }
}

// ------------------------------------------------------------ asm

void Sema::declare_label(const std::string& name, uint32_t line) {
    auto [it, inserted] = labels_.emplace(name, line);
    if (!inserted)
        error(line, "Label '" + name + "' is already defined in this function (line "
                    + std::to_string(it->second) + ")");
}

// Finds every '.label:' inside the statements of a C function, however deeply nested.
void Sema::collect_inline_labels(const Stmt& s) {
    auto each = [&](const stmt_p& p) { if (p) collect_inline_labels(*p); };
    std::visit(overloaded{
        [&](const BlockStmt& n)   { for (const auto& c : n.statements) each(c); },
        [&](const IfStmt& n)      { each(n.then_b); each(n.else_b); },
        [&](const ForStmt& n)     { each(n.body); },
        [&](const WhileStmt& n)   { each(n.body); },
        [&](const DoWhileStmt& n) { each(n.body); },
        [&](const SwitchStmt& n)  { for (const auto& c : n.cases) for (const auto& b : c.body) each(b); },
        [&](const CInlineAsmStmt& n) {
            if (auto* l = std::get_if<AsmLabel>(&n.stmt)) declare_label(l->name.name, s.line);
        },
        [&](const auto&) {},
    }, s.node);
}

// ".name" is a local label; anything else is an asm function ("/name").
void Sema::resolve_label_ref(const std::string& name, uint32_t line) {
    if (!name.empty() && name[0] == '.') {
        if (!labels_.count(name)) error(line, "Undefined label '" + name + "'");
        return;
    }
    auto it = sym.functions.find(name);
    if (it == sym.functions.end()) {
        if (names_.count(name)) error(line, "'" + name + "' is not a function");
        else                    error(line, "Undeclared function '" + name + "'");
    } else if (it->second.kind != FuncSymbol::Kind::Asm) {
        error(line, "'" + name + "' is a C function; call it with 'call " + name + "(...)'");
    }
}

// Constants, variables and '*variable' are all an operand may be: anything else would need
// code of its own, which would clobber registers behind the programmer's back.
Sema::Operand Sema::expr_operand(const Expr& e, uint32_t line) {
    using K = Operand::Kind;
    Operand op;
    const size_t before = errors_.size();
    auto t = resolve_value(e);
    if (errors_.size() != before) return op;

    std::string why;
    if (auto v = eval_const(e, why)) {
        consts_[&e] = *v;
        op.kind = K::Const; op.value = v; op.text = std::to_string(*v);
        return op;
    }
    auto address = [&](const std::string& text) {
        op.kind = K::Address; op.size = 8; op.text = text;
        return op;
    };
    auto value_at = [&](const std::optional<Type>& type, const std::string& text) {
        if (!type) return op;
        if (type->is_class()) {
            error(line, "'" + text + "' is a class value and can't be an asm operand");
            return op;
        }
        op.kind = K::Mem; op.size = size_of(*type); op.text = text;
        return op;
    };

    if (auto* l = std::get_if<literal>(&e.node); l && l->k == literal::Kind::String)
        return address("a string");

    if (auto* id = std::get_if<identifier>(&e.node)) {
        const VarInfo* v = var_of(e);
        if (!v) return op;
        if (v->kind == VarInfo::Kind::Const) {
            if (v->init && is_const_init(*v->init)) return address(id->name);
        } else {
            return v->is_array ? address(id->name) : value_at(v->type, id->name);
        }
    }
    if (auto* u = std::get_if<unary_expr>(&e.node); u && u->op == "*" && !u->postfix) {
        auto* id = std::get_if<identifier>(&u->operand->node);
        const VarInfo* v = id ? var_of(*u->operand) : nullptr;
        if (v && v->kind != VarInfo::Kind::Const) return value_at(t, "*" + id->name);
    }
    error(line, "An asm operand must be a constant, a variable or '*variable'");
    return op;
}

Sema::Operand Sema::resolve_asm_operand(const asm_operand& o, uint32_t line) {
    using K = Operand::Kind;
    auto reserved = [&](const std::string& r) {
        if (is_scratch_register(r)) error(line, "'" + r + "' is reserved for the compiler");
    };
    return std::visit(overloaded{
        [&](const RegisterOperand& r) {
            reserved(r.name);
            return Operand{K::Reg, static_cast<uint64_t>(register_bytes(r.name)), std::nullopt, r.name};
        },
        [&](const ImmediateOperand& i) {
            return Operand{K::Const, 0, i.value, std::to_string(i.value)};
        },
        [&](const MemoryOperand& m) {
            if (!is_register(m.base.name))
                error(line, "'" + m.base.name + "' is not a register");
            reserved(m.base.name);
            if (m.offset) {
                const size_t before = errors_.size();
                resolve_value(*m.offset);
                if (errors_.size() == before) {
                    if (auto v = require_const(*m.offset, "The offset in [...]")) consts_[m.offset.get()] = *v;
                }
            }
            return Operand{K::Mem, 0, std::nullopt, "[" + m.base.name + "]"};
        },
        [&](const LabelOperand& l) {
            resolve_label_ref(l.name.name, line);
            return Operand{K::Label, 0, std::nullopt, l.name.name};
        },
        [&](const ExprOperand& e) { return expr_operand(*e.value, line); },
    }, o);
}

static bool is_jump(const std::string& m) {
    static const std::unordered_set<std::string> j =
        {"jmp", "je", "jne", "jg", "jge", "jl", "jle", "ja", "jb"};
    return j.count(m) > 0;
}

static bool writes_first_operand(const std::string& m) {
    static const std::unordered_set<std::string> w =
        {"mov", "lea", "add", "sub", "xor", "and", "or", "shl", "shr",
         "pop", "inc", "dec", "neg", "not"};          // not imul: its 1-operand form only reads
    return w.count(m) > 0;
}

// Does a constant fit an operand of this many bytes (signed or unsigned reading)?
static bool fits_operand(int64_t v, uint64_t size) {
    if (size >= 8) return true;
    const int bits = static_cast<int>(size * 8);
    return v >= -(int64_t(1) << (bits - 1)) && v < (int64_t(1) << bits);
}

void Sema::resolve_asm_instruction(const AsmInstruction& i, uint32_t line) {
    using K = Operand::Kind;
    const std::string& m = i.mnemonic;
    std::vector<Operand> ops;
    for (const auto& o : i.operands) ops.push_back(resolve_asm_operand(o, line));
    if (ops.empty()) return;

    if (is_jump(m)) {
        if (ops[0].kind != K::Label) error(line, "'" + m + "' needs a '.label' operand");
        return;
    }
    for (const auto& op : ops) {
        if (op.kind == K::Invalid) return;                       // already reported
        if (op.kind == K::Label) { error(line, "A label can only be used with a jump"); return; }
    }

    const Operand& dst = ops[0];
    const bool writes = writes_first_operand(m) || (m == "imul" && ops.size() > 1);
    if (writes && (dst.kind == K::Const || dst.kind == K::Address)) {
        error(line, "'" + m + "' can't write to '" + dst.text + "'");
        return;
    }
    if ((m == "cmp" || m == "test") && (dst.kind == K::Const || dst.kind == K::Address)) {
        error(line, "The first operand of '" + m + "' must be a register or memory");
        return;
    }
    if (m == "int") {
        if (dst.kind != K::Const || *dst.value < 0 || *dst.value > 255)
            error(line, "'int' needs a constant from 0 to 255");
        return;
    }
    if (m == "push" || m == "pop") {
        if (dst.kind == K::Address)
            error(line, "'" + m + "' can't take an address; load it with 'lea' first");
        else if (dst.kind == K::Const) {
            if (*dst.value < INT32_MIN || *dst.value > INT32_MAX)
                error(line, "'push' can't take a constant wider than 32 bits");
        } else if (dst.size != 0 && dst.size != 8 && dst.size != 2) {
            error(line, "'" + m + "' needs a 64-bit (or 16-bit) operand; '" + dst.text + "' is "
                        + std::to_string(dst.size) + " byte(s)");
        }
        return;
    }
    if (m == "lea") {
        if (dst.kind != K::Reg || dst.size < 2) error(line, "'lea' needs a register destination");
        else if (ops[1].kind != K::Mem && ops[1].kind != K::Address)
            error(line, "'lea' needs a memory operand as its source");
        return;
    }
    if (m == "shl" || m == "shr") {
        const bool by_cl = ops[1].kind == K::Reg && ops[1].text == "cl";
        const int64_t limit = dst.size ? static_cast<int64_t>(dst.size * 8) : 64;
        const bool by_const = ops[1].kind == K::Const && *ops[1].value >= 0 && *ops[1].value < limit;
        if (!by_cl && !by_const)
            error(line, "'" + m + "' shifts by 'cl' or by a constant below the operand's width");
        return;
    }
    if (m == "imul") {
        if (ops.size() == 1) {
            if (dst.kind != K::Reg && dst.kind != K::Mem) error(line, "'imul' needs a register or memory operand");
            return;
        }
        if (dst.kind != K::Reg) { error(line, "'imul' needs a register destination"); return; }
        if (ops.size() == 3 && ops[2].kind != K::Const) {
            error(line, "The third operand of 'imul' must be a constant");
            return;
        }
    }
    if (ops.size() < 2) return;

    const Operand& src = ops[1];
    if (dst.kind == K::Mem && src.kind == K::Mem) {
        error(line, "'" + m + "' can't take two memory operands ('" + dst.text + "' and '" + src.text + "')");
        return;
    }
    if (src.kind == K::Address && m != "mov") {
        error(line, "Only 'mov' and 'lea' can use the address '" + src.text + "'");
        return;
    }
    if (dst.size && src.size && dst.size != src.size) {
        error(line, "Operand sizes don't match: '" + dst.text + "' is " + std::to_string(dst.size)
                    + " byte(s), '" + src.text + "' is " + std::to_string(src.size));
        return;
    }
    const Operand& last = ops.back();                            // the constant, if there is one
    if (last.kind == K::Const && dst.size) {
        const int64_t v = *last.value;
        const bool imm64_ok = m == "mov" && dst.kind == K::Reg;  // only 'mov reg64' takes 64 bits
        if (!fits_operand(v, dst.size)
            || (dst.size == 8 && !imm64_ok && (v < INT32_MIN || v > INT32_MAX)))
            error(line, "The constant " + std::to_string(v) + " is too big for '" + m + " " + dst.text + "'");
    }
}

void Sema::resolve_asm_stmt(const asm_stmt_variant& s, uint32_t line) {
    std::visit(overloaded{
        [&](const AsmLabel&)          {},                          // declared up front
        [&](const AsmInstruction& n)  { resolve_asm_instruction(n, line); },
        [&](const AsmCallStmt& n)     { resolve_label_ref(n.label.name, line); },
        [&](const AsmReturnStmt&)     {},
        [&](const AsmEnd&)            {},
    }, s);
}

void Sema::resolve_asm_function(const AsmFDecl& f) {
    labels_.clear();
    for (const auto& s : f.body)
        if (auto* l = std::get_if<AsmLabel>(&s.node)) declare_label(l->name.name, s.line);
    for (const auto& s : f.body) resolve_asm_stmt(s.node, s.line);
    labels_.clear();
}

// ------------------------------------------------------------ classes

void Sema::check_inheritance() {
    enum class State { Visiting, Done };
    std::unordered_map<const ClassDecl*, State> state;

    std::function<void(const ClassDecl&, uint32_t)> visit;
    visit = [&](const ClassDecl& c, uint32_t line) {
        state[&c] = State::Visiting;
        std::unordered_set<std::string> listed;
        for (const auto& b : c.bases) {
            if (!listed.insert(b.name.name).second)
                error(line, "'" + b.name.name + "' is listed twice as a base of '" + c.name.name + "'");
            auto it = sym.classes.find(b.name.name);
            if (it == sym.classes.end()) {
                error(line, "Unknown base class '" + b.name.name + "'");
                continue;
            }
            const ClassDecl& base = *it->second.decl;
            auto st = state.find(&base);
            if (st == state.end()) visit(base, it->second.line);
            else if (st->second == State::Visiting)
                error(line, "Inheritance cycle: '" + c.name.name + "' derives from '" + base.name.name + "'");
        }
        state[&c] = State::Done;
    };

    // Walk the program, not the hash map, so errors come out in source order.
    for (const auto& item : program.items) {
        auto* c = std::get_if<ClassDecl>(&item.node);
        if (!c) continue;
        auto it = sym.classes.find(c->name.name);
        if (it == sym.classes.end() || it->second.decl != c) continue;   // name clash: already reported
        if (!state.count(c)) visit(*c, item.line);
    }
}

// Own fields first (all of them), then public fields of the bases. A derived field hides a base one.
void Sema::add_fields_to_scope(const ClassDecl& c, bool own, uint64_t base_offset,
                               std::unordered_set<const ClassDecl*>& seen) {
    if (!seen.insert(&c).second) return;                 // diamond, or a cycle already reported
    for (const auto& sec : c.sections) {
        if (!own && sec.visibility != Visibility::Public) continue;
        for (const auto& m : sec.members)
            if (auto* f = std::get_if<FieldDecl>(&m)) {
                if (scopes_.back().count(f->name)) continue;
                VarInfo& v = new_var(VarInfo::Kind::Field, f->name, resolve_type(f->type, 0, false), 0);
                set_array(v, f->array_size.get());
                v.field = f;
                if (const ClassLayout* l = compute_layout(c)) {
                    if (auto at = l->fields.find(f); at != l->fields.end()) {
                        v.offset = base_offset + at->second.byte_offset;
                        v.bit_offset = at->second.bit_offset;
                    }
                }
                scopes_.back()[f->name] = &v;
            }
    }
    for (const auto& b : c.bases) {
        auto it = sym.classes.find(b.name.name);
        if (it == sym.classes.end()) continue;
        uint64_t at = base_offset;
        if (const ClassLayout* l = compute_layout(c)) {
            if (auto o = l->base_offsets.find(it->second.decl); o != l->base_offsets.end()) at += o->second;
        }
        add_fields_to_scope(*it->second.decl, false, at, seen);
    }
}

void Sema::resolve_class(const ClassDecl& c, uint32_t line) {
    const ClassDecl* saved_class = cur_class_;
    cur_class_ = &c;
    push_scope();
    std::unordered_set<const ClassDecl*> seen;
    add_fields_to_scope(c, true, 0, seen);

    for (const auto& sec : c.sections)
        for (const auto& m : sec.members)
            std::visit(overloaded{
                [&](const FieldDecl& f) {
                    check_declaration(resolve_type(f.type, line, false), f.name, f.array_size, f.init, false);
                },
                [&](const CFuncDecl& f) { resolve_c_function(f, line); },
                [&](const AsmFDecl& f)  { resolve_asm_function(f); },
            }, m);
    pop_scope();
    cur_class_ = saved_class;
}

VarInfo* Sema::find_local(const std::string& name) const {
    for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
        auto f = it->find(name);
        if (f != it->end()) return f->second;
    }
    return nullptr;
}

// Innermost scope, then globals, then #defines.
VarInfo* Sema::lookup(const std::string& name) {
    if (VarInfo* l = find_local(name)) return l;
    if (auto g = global_vars_.find(name); g != global_vars_.end()) return g->second;
    if (sym.defines.count(name)) return define_var(name);
    return nullptr;
}

VarInfo* Sema::define_var(const std::string& name) {
    if (auto it = define_vars_.find(name); it != define_vars_.end()) return it->second;
    auto t = define_type(name);
    if (auto it = define_vars_.find(name); it != define_vars_.end()) return it->second;   // a cyclic define
    const DefineSymbol& d = sym.defines.at(name);
    VarInfo& v = new_var(VarInfo::Kind::Const, name, t, d.line);
    v.init = d.decl->value.get();
    define_vars_[name] = &v;
    if (v.init) {
        auto saved = std::move(scopes_);
        scopes_.clear();
        const bool added = const_stack_.insert(name).second;
        std::string why;
        v.value = eval_const(*v.init, why);
        if (added) const_stack_.erase(name);
        scopes_ = std::move(saved);
    }
    return &v;
}

// The type of a #define's value, typed once, in the global scope (locals must not leak in).
std::optional<Type> Sema::define_type(const std::string& name) {
    if (auto c = define_types_.find(name); c != define_types_.end()) return c->second;
    auto it = sym.defines.find(name);
    if (it == sym.defines.end()) return std::nullopt;

    if (!typing_defines_.insert(name).second) {
        error(it->second.line, "'" + name + "' is defined in terms of itself");
        return std::nullopt;
    }
    auto saved = std::move(scopes_);
    scopes_.clear();
    std::optional<Type> t;
    if (it->second.decl->value) t = resolve_value(*it->second.decl->value);
    scopes_ = std::move(saved);
    typing_defines_.erase(name);

    define_types_[name] = t;
    return t;
}

std::optional<Type> Sema::resolve_value(const Expr& e) {
    auto t = resolve_expr(e);
    if (auto* c = std::get_if<call_expr>(&e.node)) {
        auto f = sym.functions.find(c->callee.name);
        if (f != sym.functions.end() && f->second.kind == FuncSymbol::Kind::Asm) {
            error(e.line, "'" + c->callee.name + "' is an asm function, so calling it gives no value");
            return std::nullopt;
        }
    }
    if (t && t->is_void()) {
        error(e.line, "A void value can't be used here");
        return std::nullopt;
    }
    return t;
}
std::optional<Type> Sema::resolve_value(const expr_p& e) {
    if (!e) return std::nullopt;
    return resolve_value(*e);
}

// ------------------------------------------------------------ constants

std::optional<int64_t> Sema::eval_const(const Expr& e, std::string& why) {
    return std::visit(overloaded{
        [&](const literal& n) -> std::optional<int64_t> {
            if (n.k != literal::Kind::Int) { why = "only integer constants are supported"; return std::nullopt; }
            auto v = parse_int_literal(n.raw_val);
            if (!v) why = "invalid or too large integer literal";
            return v;
        },
        [&](const identifier& n) -> std::optional<int64_t> {
            if (find_local(n.name) || sym.globals.count(n.name)) {
                why = "'" + n.name + "' is a variable, not a constant";
                return std::nullopt;
            }
            auto it = sym.defines.find(n.name);
            if (it == sym.defines.end() || !it->second.decl->value) return std::nullopt;   // undeclared: reported elsewhere
            if (!const_stack_.insert(n.name).second) {
                why = "'" + n.name + "' is defined in terms of itself";
                return std::nullopt;
            }
            auto saved = std::move(scopes_);                // the define's value sees only globals
            scopes_.clear();
            auto v = eval_const(*it->second.decl->value, why);
            scopes_ = std::move(saved);
            const_stack_.erase(n.name);
            return v;
        },
        [&](const unary_expr& n) -> std::optional<int64_t> {
            if (n.postfix || (n.op != "-" && n.op != "~" && n.op != "!")) {
                why = "not a constant expression";
                return std::nullopt;
            }
            auto v = eval_const(*n.operand, why);
            if (!v) return std::nullopt;
            if (n.op == "-") return static_cast<int64_t>(0 - static_cast<uint64_t>(*v));
            if (n.op == "~") return ~*v;
            return static_cast<int64_t>(*v == 0);
        },
        [&](const binary_expr& n) -> std::optional<int64_t> {
            auto a = eval_const(*n.left, why);
            if (!a) return std::nullopt;
            auto b = eval_const(*n.right, why);
            if (!b) return std::nullopt;
            const int64_t x = *a, y = *b;
            const uint64_t ux = static_cast<uint64_t>(x), uy = static_cast<uint64_t>(y);
            const std::string& op = n.op;

            if (op == "+") return static_cast<int64_t>(ux + uy);
            if (op == "-") return static_cast<int64_t>(ux - uy);
            if (op == "*") return static_cast<int64_t>(ux * uy);
            if (op == "/" || op == "%") {
                if (y == 0) { why = "division by zero"; return std::nullopt; }
                if (y == -1) return op == "/" ? static_cast<int64_t>(0 - ux) : int64_t(0);
                return op == "/" ? x / y : x % y;
            }
            if (op == "<<" || op == ">>") {
                if (y < 0 || y >= 64) { why = "shift amount out of range"; return std::nullopt; }
                return op == "<<" ? static_cast<int64_t>(ux << static_cast<int>(y)) : (x >> static_cast<int>(y));
            }
            if (op == "&")  return x & y;
            if (op == "|")  return x | y;
            if (op == "^")  return x ^ y;
            if (op == "==") return static_cast<int64_t>(x == y);
            if (op == "!=") return static_cast<int64_t>(x != y);
            if (op == "<")  return static_cast<int64_t>(x < y);
            if (op == ">")  return static_cast<int64_t>(x > y);
            if (op == "<=") return static_cast<int64_t>(x <= y);
            if (op == ">=") return static_cast<int64_t>(x >= y);
            if (op == "&&") return static_cast<int64_t>(x != 0 && y != 0);
            if (op == "||") return static_cast<int64_t>(x != 0 || y != 0);
            why = "not a constant expression";
            return std::nullopt;
        },
        [&](const sizeof_expr& n) -> std::optional<int64_t> {
            auto t = resolve_type(n.type_name, e.line, false);
            if (!t)            { why = "unknown type '" + n.type_name.name + "'"; return std::nullopt; }
            if (t->is_void())  { why = "sizeof(void) is meaningless";             return std::nullopt; }
            return static_cast<int64_t>(size_of(*t));
        },
        [&](const auto&) -> std::optional<int64_t> {
            why = "not a constant expression";
            return std::nullopt;
        },
    }, e.node);
}

// ------------------------------------------------------------ conversions, l-values

bool Sema::check_convert(const Type& from, const Type& to, const Expr* src, uint32_t line,
                         const std::string& ctx) {
    const std::string in = ctx.empty() ? "" : " in " + ctx;
    auto fail = [&]() {
        error(line, "Cannot convert '" + from.str() + "' to '" + to.str() + "'" + in);
        return false;
    };

    if (from.is_void() || to.is_void()) return fail();
    if (from.is_class() && from == to) {
        error(line, "Copying a class by value ('" + from.str() + "') is not supported yet" + in);
        return false;
    }
    if (from == to) return true;

    if (from.is_arith() && to.is_arith()) {
        if (to.is_integer() && src) {                       // a constant must fit its target
            std::string why;
            if (auto v = eval_const(*src, why); v && !fits(*v, to)) {
                error(line, "Constant " + std::to_string(*v) + " does not fit in '" + to.str() + "'" + in);
                return false;
            }
        }
        return true;
    }
    if (from.is_pointer() && to.is_pointer())
        return (from.is_void_ptr() || to.is_void_ptr()) ? true : fail();
    if (from.is_integer() && to.is_pointer()) return true;                // no cast syntax yet
    if (from.is_pointer() && to.is_integer())
        return (to.width == 64 && (to.base == Type::Base::Int || to.base == Type::Base::UInt)) ? true : fail();
    return fail();
}

// 'action' reads as "Can't <action> ...": "assign to", "modify", "take the address of".
bool Sema::check_lvalue(const Expr& e, uint32_t line, const char* action, bool allow_array) {
    if (auto* id = std::get_if<identifier>(&e.node)) {
        const VarInfo* v = lookup(id->name);
        if (!v) return false;                                            // undeclared: already reported
        if (v->kind == VarInfo::Kind::Const) {
            error(line, std::string("Can't ") + action + " the constant '" + id->name + "'");
            return false;
        }
        if (v->is_array && !allow_array) {
            error(line, std::string("Can't ") + action + " the array '" + id->name + "'");
            return false;
        }
        return true;
    }
    if (auto* s = std::get_if<suffix_expr>(&e.node)) {
        const MemberInfo* m = member_of(e);
        if (m && m->is_array && !allow_array) {
            error(line, std::string("Can't ") + action + " the array '" + s->suffix.name + "'");
            return false;
        }
        return true;
    }
    if (std::holds_alternative<index_expr>(e.node)) return true;
    if (auto* u = std::get_if<unary_expr>(&e.node))
        if (u->op == "*" && !u->postfix) return true;
    error(line, std::string("Can't ") + action + " this expression");
    return false;
}

// ------------------------------------------------------------ operators, members

std::optional<Type> Sema::binary_result(const std::string& op, const Type& l, const Type& r, uint32_t line) {
    auto bad = [&]() -> std::optional<Type> {
        error(line, "Invalid operands to '" + op + "': '" + l.str() + "' and '" + r.str() + "'");
        return std::nullopt;
    };

    if (op == "&&" || op == "||")
        return (l.is_scalar() && r.is_scalar()) ? std::optional<Type>(bool_type()) : bad();

    if (op == "==" || op == "!=" || op == "<" || op == ">" || op == "<=" || op == ">=") {
        if (l.is_arith() && r.is_arith()) return bool_type();
        if (l.is_pointer() && r.is_pointer())
            return (l == r || l.is_void_ptr() || r.is_void_ptr()) ? std::optional<Type>(bool_type()) : bad();
        if ((l.is_pointer() && r.is_integer()) || (l.is_integer() && r.is_pointer())) return bool_type();
        return bad();
    }

    if (op == "+") {
        if (l.is_arith() && r.is_arith()) return common_arith(l, r);
        if (l.is_pointer() && r.is_integer()) return l.is_void_ptr() ? bad() : std::optional<Type>(l);
        if (l.is_integer() && r.is_pointer()) return r.is_void_ptr() ? bad() : std::optional<Type>(r);
        return bad();
    }
    if (op == "-") {
        if (l.is_arith() && r.is_arith()) return common_arith(l, r);
        if (l.is_pointer() && r.is_integer()) return l.is_void_ptr() ? bad() : std::optional<Type>(l);
        if (l.is_pointer() && r == l && !l.is_void_ptr()) return int_type(64, true);
        return bad();
    }
    if (op == "*" || op == "/")
        return (l.is_arith() && r.is_arith()) ? std::optional<Type>(common_arith(l, r)) : bad();

    if (op == "%" || op == "&" || op == "|" || op == "^")
        return (l.is_integer() && r.is_integer()) ? std::optional<Type>(common_arith(l, r)) : bad();

    if (op == "<<" || op == ">>")                      // the result has the (promoted) type of the left side
        return (l.is_integer() && r.is_integer())
                   ? std::optional<Type>(common_arith(l, int_type(32, true))) : bad();

    return bad();
}

// Own fields first, then bases, depth first.
std::optional<Sema::FieldHit> Sema::find_field(const ClassDecl& c, const std::string& name,
                                               std::unordered_set<const ClassDecl*>& seen) {
    if (!seen.insert(&c).second) return std::nullopt;
    const ClassLayout* layout = compute_layout(c);
    for (const auto& sec : c.sections)
        for (const auto& m : sec.members)
            if (auto* f = std::get_if<FieldDecl>(&m))
                if (f->name == name) {
                    FieldHit hit{f, &c, sec.visibility, 0, 0};
                    if (layout) {
                        if (auto at = layout->fields.find(f); at != layout->fields.end()) {
                            hit.offset = at->second.byte_offset;
                            hit.bit_offset = at->second.bit_offset;
                        }
                    }
                    return hit;
                }
    for (const auto& b : c.bases) {
        auto it = sym.classes.find(b.name.name);
        if (it == sym.classes.end()) continue;
        if (auto hit = find_field(*it->second.decl, name, seen)) {
            if (layout) {
                if (auto o = layout->base_offsets.find(it->second.decl); o != layout->base_offsets.end())
                    hit->offset += o->second;
            }
            return hit;
        }
    }
    return std::nullopt;
}


// ------------------------------------------------------------ constants and declarations (3b)

std::optional<int64_t> Sema::require_const(const Expr& e, const std::string& what) {
    std::string why;
    auto v = eval_const(e, why);
    if (!v) {
        std::string msg = what + " must be a constant expression";
        if (!why.empty()) msg += " (" + why + ")";
        error(e.line, msg);
    }
    return v;
}

// What may initialize a global: an integer constant, a float or string literal, '-' of those,
// '&global', or a #define that is itself one of those.
bool Sema::is_const_init(const Expr& e) {
    std::string why;
    if (eval_const(e, why)) return true;
    if (auto* l = std::get_if<literal>(&e.node)) return l->k != literal::Kind::Int;
    if (auto* u = std::get_if<unary_expr>(&e.node)) {
        if (u->postfix) return false;
        if (u->op == "-") return is_const_init(*u->operand);
        if (u->op == "&") {
            auto* id = std::get_if<identifier>(&u->operand->node);
            return id && sym.globals.count(id->name) && !find_local(id->name);
        }
        return false;
    }
    if (auto* id = std::get_if<identifier>(&e.node)) {
        if (find_local(id->name) || sym.globals.count(id->name)) return false;
        auto it = sym.defines.find(id->name);
        if (it == sym.defines.end() || !it->second.decl->value) return false;
        if (!const_stack_.insert(id->name).second) return false;
        bool ok = is_const_init(*it->second.decl->value);
        const_stack_.erase(id->name);
        return ok;
    }
    return false;
}

// Bytes a string literal occupies once its escapes are processed, without the final 0.
static uint64_t string_bytes(const std::string& raw) {
    uint64_t n = 0;
    for (size_t i = 0; i < raw.size(); ++i, ++n) {
        if (raw[i] != '\\' || i + 1 >= raw.size()) continue;
        ++i;                                                   // the character after '\'
        auto more = [&](int max, int (*ok)(int)) {
            while (max-- > 0 && i + 1 < raw.size() && ok(static_cast<unsigned char>(raw[i + 1]))) ++i;
        };
        if (raw[i] == 'x') more(2, [](int c) -> int { return std::isxdigit(c); });
        else if (raw[i] >= '0' && raw[i] <= '7') more(2, [](int c) -> int { return c >= '0' && c <= '7'; });
    }
    return n;
}

// One place for 'T name[size] = init' in locals, globals and class fields.
void Sema::check_declaration(const std::optional<Type>& decl_type, const std::string& name,
                             const expr_p& array_size, const expr_p& init, bool const_init) {
    const std::optional<Type> t = (decl_type && decl_type->is_void()) ? std::optional<Type>() : decl_type;

    std::optional<int64_t> count;
    if (array_size && t && t->base == Type::Base::Bit && !t->is_pointer())
        error(array_size->line, "Arrays of 'bit' ('" + name + "') are not supported yet");
    if (array_size) {
        auto st = resolve_value(array_size);
        if (st && !st->is_integer()) {
            error(array_size->line, "The size of array '" + name + "' must be an integer, not '" + st->str() + "'");
        } else if (st) {
            count = require_const(*array_size, "The size of array '" + name + "'");
            if (count && *count <= 0) {
                error(array_size->line, "The size of array '" + name + "' must be positive");
                count.reset();
            }
        }
    }
    if (!init) return;

    const std::string ctx = "initializer of '" + name + "'";
    auto need_const = [&](const Expr& e) {
        if (!const_init) return;
        std::string why;
        if (auto v = eval_const(e, why)) consts_[&e] = *v;
        else if (!is_const_init(e))
            error(e.line, "The initializer of global '" + name + "' must be a constant");
    };

    if (auto* list = std::get_if<init_list_expr>(&init->node)) {
        for (const auto& el : list->elements) {
            if (std::holds_alternative<init_list_expr>(el->node)) {
                error(el->line, "Nested initializer lists are not supported");
                continue;
            }
            auto et = resolve_value(el);
            if (array_size && t && et) check_convert(*et, *t, el.get(), el->line, ctx);
            need_const(*el);
        }
        if (!array_size) {
            error(init->line, "'" + name + "' is not an array and can't take an initializer list");
        } else if (count && static_cast<int64_t>(list->elements.size()) > *count) {
            error(init->line, "Too many initializers for '" + name + "' ("
                              + std::to_string(list->elements.size()) + " for size " + std::to_string(*count) + ")");
        }
        return;
    }

    auto vt = resolve_value(init);
    if (array_size) {
        auto* lit = std::get_if<literal>(&init->node);
        bool string_into_chars = lit && lit->k == literal::Kind::String
                                 && t && t->base == Type::Base::Char && !t->is_pointer();
        if (!string_into_chars) {
            error(init->line, "The array '" + name + "' needs an initializer list { ... }");
        } else if (count) {
            const uint64_t need = string_bytes(lit->raw_val) + 1;      // + the final 0
            if (need > static_cast<uint64_t>(*count))
                error(init->line, "The string needs " + std::to_string(need) + " bytes but '" + name
                                  + "' has " + std::to_string(*count));
        }
        return;
    }
    if (t && vt) check_convert(*vt, *t, init.get(), init->line, ctx);
    need_const(*init);
}

// ------------------------------------------------------------ class layout (3b)
//
// Bases first, in order; then the fields in declaration order. Every field is aligned to its natural
// alignment (at most 8). Consecutive plain 'bit' fields share bytes, 8 to a byte. A 'bit' array is
// packed to ceil(n/8) bytes. The size is rounded up to the alignment, and an empty class is 1 byte.

uint64_t Sema::size_of(const Type& t) {
    if (t.is_pointer()) return 8;
    if (t.is_class()) {
        const ClassLayout* l = compute_layout(*t.cls);
        return l ? l->size : 0;
    }
    return t.size_bytes();
}

uint64_t Sema::align_of(const Type& t) {
    if (t.is_pointer()) return 8;
    if (t.is_class()) {
        const ClassLayout* l = compute_layout(*t.cls);
        return l ? l->align : 1;
    }
    uint64_t s = t.size_bytes();
    return s == 0 ? 1 : std::min<uint64_t>(s, 8);
}

const Sema::ClassLayout* Sema::compute_layout(const ClassDecl& c) {
    if (auto it = layouts_.find(&c); it != layouts_.end()) return &it->second;
    if (!laying_out_.insert(&c).second) return nullptr;       // in progress: an inheritance cycle, already reported

    auto cs = sym.classes.find(c.name.name);
    const uint32_t line = cs != sym.classes.end() ? cs->second.line : 0;

    auto saved_scopes = std::move(scopes_);                    // constants in here see only globals
    scopes_.clear();

    auto align_up = [](uint64_t v, uint64_t a) { return (v + a - 1) / a * a; };
    ClassLayout L;
    uint64_t off = 0, align = 1;
    bool bit_open = false;
    uint64_t bit_byte = 0;
    int bits_used = 0;

    for (const auto& b : c.bases) {
        auto it = sym.classes.find(b.name.name);
        if (it == sym.classes.end()) continue;
        const ClassLayout* bl = compute_layout(*it->second.decl);
        if (!bl) continue;
        off = align_up(off, bl->align);
        L.base_offsets.emplace(it->second.decl, off);
        off += bl->size;
        align = std::max<uint64_t>(align, bl->align);
    }

    for (const auto& sec : c.sections)
        for (const auto& m : sec.members) {
            auto* f = std::get_if<FieldDecl>(&m);
            if (!f) continue;
            auto t = resolve_type(f->type, 0, false);
            if (!t || t->is_void()) continue;                  // already reported

            if (t->is_class() && laying_out_.count(t->cls)) {
                error(line, "'" + c.name.name + "' can't contain '" + t->cls->name.name
                            + "' by value (it would have infinite size)");
                continue;
            }

            uint64_t count = 1;
            if (f->array_size) {
                std::string why;
                auto n = eval_const(*f->array_size, why);
                if (n && *n > 0) count = static_cast<uint64_t>(*n);   // a bad size is reported elsewhere
            }

            const bool is_bit = t->base == Type::Base::Bit && !t->is_pointer();
            if (is_bit && !f->array_size) {
                if (!bit_open || bits_used == 8) {
                    bit_byte = off;
                    off += 1;
                    bits_used = 0;
                    bit_open = true;
                }
                L.fields[f] = FieldLayout{bit_byte, bits_used++};
                continue;
            }
            bit_open = false;

            uint64_t sz, al;
            if (is_bit) { sz = (count + 7) / 8; al = 1; }
            else        { sz = size_of(*t) * count; al = align_of(*t); }
            off = align_up(off, al);
            L.fields[f] = FieldLayout{off, 0};
            off += sz;
            align = std::max<uint64_t>(align, al);
        }

    scopes_ = std::move(saved_scopes);
    laying_out_.erase(&c);

    L.align = align;
    L.size = off == 0 ? 1 : align_up(off, align);
    return &layouts_.emplace(&c, std::move(L)).first->second;
}

void Sema::check_layouts() {
    for (const auto& item : program.items) {
        auto* c = std::get_if<ClassDecl>(&item.node);
        if (!c) continue;
        auto it = sym.classes.find(c->name.name);
        if (it == sym.classes.end() || it->second.decl != c) continue;   // a name clash: already reported
        compute_layout(*c);
    }
}