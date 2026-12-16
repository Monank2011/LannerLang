#pragma once
#include <string>
#include "ast.hpp"

// Canonical, deterministic text dump of a parsed Program. This is the reference output the
// Lanner-written parser (selfhost/frontend) must reproduce byte for byte.
std::string dumpProgramAst(const Program& program);
