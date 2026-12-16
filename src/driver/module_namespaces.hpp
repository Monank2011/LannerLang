#pragma once
#include <map>
#include <set>
#include <string>

// Lanner 4.0.0: `import "lexer.lan" as lex` gives an imported file its own namespace.
//
// The module loader includes imported files textually, so namespaces are implemented as a
// token-level rewrite of each module's own source before inclusion. Every top-level name declared
// by the module is mangled to `alias__name`, and every qualified use `alias.name` in an importing
// file collapses to the same mangled identifier. Both parsers and the typechecker then see ordinary
// names; nothing downstream knows modules exist.
struct ModuleInfo {
    std::string prefix;            // "" for a plain import, "alias__" for an aliased one
    std::set<std::string> names;   // top-level names the module declares (externs excluded)
};

// Top-level names declared by `source` (import lines must already be blanked). A lex/parse error
// yields an empty set; the real compile reports the error with proper positions later.
std::set<std::string> collectDeclaredNames(const std::string& source);

// Rewrites `source`: mangles `ownNames` with `ownPrefix` and collapses `alias.name` references for
// every alias in `aliases`. Line structure is preserved (only identifier text changes).
std::string rewriteModuleSource(const std::string& source,
                                const std::set<std::string>& ownNames,
                                const std::string& ownPrefix,
                                const std::map<std::string, ModuleInfo>& aliases);
