#include <iostream>
#include <iomanip>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "lexer/lexer.h"
#include "lexer/token.h"
#include "ast/ast.h"
#include "ast/ast_dump.h"
#include "parser/parser.h"
#include "sema/sema.h"
#include "sema/types.h"
#include "codegen/codegen.h"
#include "library/library.h"
#include <stdexcept>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
namespace fs = std::filesystem;

// Runs a program without a shell, optionally with stdin and stdout redirected to files.
static bool run(std::vector<std::string> args, const std::string& in = "", const std::string& out = "") {
    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);

    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    if (!in.empty())  posix_spawn_file_actions_addopen(&files, 0, in.c_str(), O_RDONLY, 0);
    if (!out.empty()) posix_spawn_file_actions_addopen(&files, 1, out.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);

    pid_t pid = 0;
    const int error = posix_spawnp(&pid, argv[0], &files, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&files);
    if (error != 0) {
        std::cerr << "vnm: can't run '" << args[0] << "': " << std::strerror(error) << "\n";
        return false;
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return true;
    std::cerr << "vnm: '" << args[0] << "' failed\n";
    return false;
}

// Assembly -> (peephole) -> assembly on stdout, or an executable called 'output'.
static bool finish(const std::string& assembly, const std::string& output,
                   const fs::path& peephole, bool only_assembly) {
    char name[] = "/tmp/vnm.XXXXXX";
    if (!mkdtemp(name)) { std::cerr << "vnm: can't create a temporary directory\n"; return false; }
    const fs::path dir = name;
    std::string source = (dir / "out.asm").string();
    const std::string object = (dir / "out.o").string();
    std::ofstream(source) << assembly;

    bool ok = true;
    if (!peephole.empty()) {
        if (assembly.size() >= 65535) {          // the size of peephole.vnm's buffer
            std::cerr << "vnm: warning: too big for the peephole pass, not optimizing\n";
        } else {
            const std::string optimized = (dir / "opt.asm").string();
            ok = run({peephole.string()}, source, optimized);
            source = optimized;
        }
    }
    if (ok && only_assembly) {
        std::cout << std::ifstream(source).rdbuf();
    } else if (ok) {
        ok = run({"nasm", "-f", "macho64", source, "-o", object})
             && run({"clang", "-arch", "x86_64", object, "-o", output,
                     "-Wl,-e,_start", "-Wl,-w"});          // -w: no linker warnings
    }
    if (ok) fs::remove_all(dir);
    else    std::cerr << "vnm: the generated files are in " << dir.string() << "\n";
    return ok;
}

static void debug_print_tokens(const std::vector<Token>& tokens) {
    for (const auto& tok : tokens) {
        std::cout << std::left << std::setw(20) << token_type_to_string(tok.type)
                  << " | line " << std::setw(4) << tok.line
                  << " | '" << tok.lexeme << "'"
                  << "\n";
    }
}

static void print_usage(const char* prog) {
    std::cerr << "Usage: " << prog << " [options] <file.vnm>\n"
              << "  -o <path>    name of the executable (default: the file's name without '.vnm')\n"
              << "  -O           run the peephole optimizer\n"
              << "  -S           print the assembly instead of building an executable\n"
              << "  --lib <dir>  library folder (default: 'lib' next to the compiler)\n"
              << "  --tokens     print the token stream and stop\n"
              << "  --dump-ast   print the parsed AST and stop\n";
}

int main(int argc, char* argv[]) {
    bool show_tokens = false;
    bool dump_ast = false;
    bool optimize = false;
    bool only_assembly = false;
    std::string path, output;
    const fs::path home = fs::path(argv[0]).parent_path();   // where the compiler is
    std::string lib_dir = (home / "lib").string();

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--tokens") {
            show_tokens = true;
        } else if (arg == "--dump-ast") {
            dump_ast = true;
        } else if (arg == "--lib" && i + 1 < argc) {
            lib_dir = argv[++i];
        } else if (arg == "-o" && i + 1 < argc) {
            output = argv[++i];
        } else if (arg == "-O") {
            optimize = true;
        } else if (arg == "-S") {
            only_assembly = true;
        } else if (arg.rfind("-", 0) == 0) {
            std::cerr << "Error: unknown option '" << arg << "'\n";
            print_usage(argv[0]);
            return 1;
        } else {
            path = arg;
        }
    }

    if (path.empty()) {
        print_usage(argv[0]);
        return 1;
    }

    std::ifstream file(path);
    if (!file) {
        std::cerr << "Error: could not open file '" << path << "'\n";
        return 1;
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    std::string source = buffer.str();

    Lexer lexer(source);
    std::vector<Token> tokens = lexer.tokenize();

    // Print before the parser takes ownership: std::move leaves `tokens` empty.
    if (show_tokens) {
        std::cout << "Tokenized " << tokens.size() << " tokens from '" << path << "':\n\n";
        debug_print_tokens(tokens);
    }

    Parser parser(std::move(tokens));
    Program program = parser.parse();


    // Errors go to stderr, the AST to stdout, so `--dump-ast > file` captures only the tree.
    for (const auto& e : parser.errors())
        std::cerr << path << ":" << e.line << ": " << e.msg << "\n";

    // Dumped even when there are errors: a partial tree is useful for debugging.
    if (dump_ast) std::cout << dump_program(program);

    if (!parser.errors().empty()) return 1;
    if (show_tokens || dump_ast) return 0;

    const auto lib_errors = link_libraries(program, lib_dir);
    for (const auto& e : lib_errors) std::cerr << e << "\n";
    if (!lib_errors.empty()) return 1;

    Sema sema(program);
    sema.analyze();
    for (const auto& e : sema.errors())
        std::cerr << path << ":" << e.line << ": " << e.msg << "\n";
    if (!sema.errors().empty()) return 1;

    std::string assembly;
    try {
        CodeGen gen(program, sema);
        assembly = gen.generate();
    } catch (const std::runtime_error& e) {
        std::cerr << path << ":" << e.what() << "\n";
        return 1;
    }

    if (output.empty()) output = fs::path(path).stem().string();
    if (!only_assembly && fs::weakly_canonical(output) == fs::weakly_canonical(path)) {
        std::cerr << "vnm: the executable would overwrite '" << path << "'; choose a name with -o\n";
        return 1;
    }
    fs::path peephole;
    if (optimize) {
        peephole = (home.empty() ? fs::path(".") : home) / "build" / "out" / "peephole";
        if (!fs::exists(peephole)) {
            std::cerr << "vnm: " << peephole.string() << " is missing; run 'make' first\n";
            return 1;
        }
    }
    return finish(assembly, output, peephole, only_assembly) ? 0 : 1;
}