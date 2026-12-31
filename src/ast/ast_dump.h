#pragma once
#include <string>
#include "ast.h"

// Deterministic, diff-friendly text dump of the AST, for debugging and golden-file tests.
// Never crashes on incomplete trees: null children print as <null>.
//
// dump_expr / dump_stmt  : a single node (statements may span several lines)
// dump_program           : the whole program; with show_lines each top-level item is
//                          prefixed with "@<line> " (off by default so that editing a test
//                          file doesn't change its expected output)
std::string dump_expr(const Expr& e);
std::string dump_stmt(const Stmt& s);
std::string dump_program(const Program& p, bool show_lines = false);

