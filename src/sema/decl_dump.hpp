#pragma once
#include <string>
#include "../parser/ast.hpp"

// Canonical text dump of declaration-level semantic analysis for a parsed Program. This is the
// reference output the Lanner-written typechecker (selfhost/frontend/decls.lan) must reproduce
// byte for byte. Runs TypeChecker::checkDeclarations; on success prints every declaration in
// source order with its resolved types, on failure prints only `ERROR <message>`.
//
//   struct NAME [packed]            / "  field NAME: TYPE"
//   enum NAME                       / "  variant NAME = VALUE"
//   fn NAME [extern] [unsafe]       / "  param NAME: TYPE" ... "  return: TYPE"
//   static NAME: TYPE [mut] [threadlocal] [extern] align=N [section="..."]
std::string dumpDecls(Program& program, bool& failed);
