#include "library.h"
#include <algorithm>
#include <fstream>
#include <list>
#include <set>
#include <sstream>
#include <variant>
#include "lexer/lexer.h"
#include "parser/parser.h"

namespace {

struct Linker {
    std::string lib_dir;
    std::vector<std::string> errors;
    std::set<std::string> loaded;               // libraries already read
    std::set<std::string> visible;              // "std:io", or "std:*" for a whole library
    std::set<std::string> imported;             // functions already brought in
    std::list<std::pair<std::string, Program>> libraries;    // name, AST
    std::vector<TopLevelItem> data, code;       // what the program gains

    void include(const IncludeDirective& inc) {
        const std::string lib = inc.from.empty() ? inc.library : inc.from;
        visible.insert(lib + ":" + (inc.from.empty() ? "*" : inc.library));
        load(lib);
    }

void load(const std::string& name) {
    if (!loaded.insert(name).second) return;
    std::string path = lib_dir + "/" + name + ".vnm";
    std::ifstream file(path);
#ifdef VNM_LIB_DIR
    if (!file) {                       // not in the dev tree: try the installed stdlib
        path = std::string(VNM_LIB_DIR) + "/" + name + ".vnm";
        file.open(path);
    }
#endif
    if (!file) { errors.push_back(path + ": library not found"); return; }        std::stringstream text;
        text << file.rdbuf();

        Lexer lexer(text.str());
        Parser parser(lexer.tokenize());
        libraries.emplace_back(name, parser.parse());
        Program& program = libraries.back().second;
        for (const auto& e : parser.errors())
            errors.push_back(path + ":" + std::to_string(e.line) + ": " + e.msg);

        for (auto& item : program.items)        // libraries it includes come first
            if (auto* inc = std::get_if<IncludeDirective>(&item.node)) include(*inc);
        for (auto& item : program.items)
            if (std::holds_alternative<DefineDirective>(item.node) || std::holds_alternative<VarDecl>(item.node))
                data.push_back(std::move(item));
        for (auto& item : program.items)
            if (auto* init = std::get_if<InitDirective>(&item.node))
                if (!bring_in(init->argument, item.line))
                    errors.push_back(path + ":" + std::to_string(item.line) + ": #init can't find '"
                                     + init->argument + "'");
    }

    // Moves the function called 'name' out of an included library. False if there isn't one.
    bool bring_in(const std::string& name, uint32_t line) {
        if (imported.count(name)) return true;
        for (auto& [lib, program] : libraries) {
            for (auto& item : program.items) {
                if (auto* f = std::get_if<CFuncDecl>(&item.node);
                    f && f->name.name == name && visible.count(lib + ":*"))
                    return take(std::move(*f), name, line);
                auto* cls = std::get_if<ClassDecl>(&item.node);
                if (!cls || !(visible.count(lib + ":*") || visible.count(lib + ":" + cls->name.name))) continue;
                for (auto& section : cls->sections) {
                    if (section.visibility != Visibility::Public) continue;
                    for (auto& member : section.members)
                        if (auto* f = std::get_if<CFuncDecl>(&member); f && f->name.name == name)
                            return take(std::move(*f), name, line);
                }
            }
        }
        return false;
    }

    bool take(CFuncDecl f, const std::string& name, uint32_t line) {
        imported.insert(name);
        code.push_back(TopLevelItem{std::move(f), line});
        return true;
    }
};

TopLevelItem section(const std::string& name) {
    SectionDecl s;
    s.name.name = name;
    return TopLevelItem{std::move(s), 0};
}

} // namespace

std::vector<std::string> link_libraries(Program& program, const std::string& lib_dir) {
    Linker linker;
    linker.lib_dir = lib_dir;

    for (const auto& item : program.items)
        if (auto* inc = std::get_if<IncludeDirective>(&item.node)) linker.include(*inc);

    // An '#init' that names a library function is used up here; any other is left for sema.
    auto& items = program.items;
    items.erase(std::remove_if(items.begin(), items.end(), [&](const TopLevelItem& item) {
        auto* init = std::get_if<InitDirective>(&item.node);
        return init && linker.bring_in(init->argument, item.line);
    }), items.end());

    if (!linker.data.empty()) {
        items.push_back(section("data"));
        for (auto& item : linker.data) items.push_back(std::move(item));
    }
    if (!linker.code.empty()) {
        items.push_back(section("text"));
        for (auto& item : linker.code) items.push_back(std::move(item));
    }
    return linker.errors;
}