#pragma once
#include <string>
#include <vector>
#include "ast/ast.h"

// Resolves '#include' and '#init' before semantic analysis. An '#include' brings in a library's
// data; '#init f()' brings in the function 'f'. Each is done once, like '#pragma once'.
// Returns the error messages (empty on success).
std::vector<std::string> link_libraries(Program& program, const std::string& lib_dir);