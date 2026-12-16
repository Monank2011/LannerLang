#pragma once
#include <string>
#include "../parser/ast.hpp"

// Canonical text dump of the comptime evaluator's results for a parsed Program. This is the
// reference output the Lanner-written evaluator (selfhost/frontend) must reproduce byte for byte.
//
//   comptime NAME = int 42 | float 0x<ieee bits> | bool true | string "text"
//   arraysize L:C = N                       (every [N]T size expression in declarations)
//   ERROR <message>                         (first failure; evaluation stops)
std::string dumpComptime(const Program& program, bool& failed);
