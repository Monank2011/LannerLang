# Nesting parity families. Each family maps n -> a complete Lanner source file nesting n levels.
def chain(n):   return "main() i32:\n    x: i32 = " + "+".join(["1"]*n) + "\n    return 0\n"
def paren(n):   return "main() i32:\n    x: i32 = " + "("*n + "1" + ")"*n + "\n    return 0\n"
def unary(n):   return "main() i32:\n    x: i32 = " + "-"*n + "1\n    return 0\n"
def notchain(n):return "main() i32:\n    x: bool = " + "!"*n + "true\n    return 0\n"
def callnest(n):return "f(a: i32) i32:\n    return a\n\nmain() i32:\n    x: i32 = " + "f("*n + "1" + ")"*n + "\n    return 0\n"
def ifnest(n):
    lines = ["main() i32:", "    x: i32 = 1"]
    ind = "    "
    for i in range(n):
        lines.append(ind + "if x > 0:")
        ind += "    "
    lines.append(ind + "x = 2")
    lines.append("    return x")
    return "\n".join(lines) + "\n"
def andchain(n):return "main() i32:\n    x: bool = " + " && ".join(["true"]*n) + "\n    return 0\n"
def cmpchain_mixed(n): return "main() i32:\n    x: i32 = " + " + ".join(["(1*2)"]*n) + "\n    return 0\n"
FAMILIES = {"chain":chain,"paren":paren,"unary":unary,"not":notchain,"call":callnest,"if":ifnest,"and":andchain,"mulparen":cmpchain_mixed}
def ctchain(n): return "comptime X = " + "+".join(["1"]*n) + "\n\nmain() i32:\n    return X\n"
def castchain(n): return "main() i32:\n    x: i32 = 1" + " as i32"*n + "\n    return x\n"
def whilenest(n):
    lines = ["main() i32:", "    x: i32 = 0"]
    ind = "    "
    for i in range(n):
        lines.append(ind + "while x < 1:")
        ind += "    "
    lines.append(ind + "x = 1")
    lines.append("    return x")
    return "\n".join(lines) + "\n"
# v11: postfix field chains. n nested single-field struct types give an n-link chain
# x.f.f.f...; the postfix loop is flat for the grammar, so only the shape walker bounds it.
def fieldchain(n):
    types = ["S0[a: i32]"]
    for i in range(1, n + 1):
        types.append("S%d[f: S%d]" % (i, i - 1))
    lit = "0"
    for i in range(n):
        lit = "S%d[f: %s]" % (i, lit) if i > 0 else "S0[a: %s]" % lit
    # value of type Sn: nest from the inside out
    lit = "S0[a: 0]"
    for i in range(1, n + 1):
        lit = "S%d[f: %s]" % (i, lit)
    body = ["main() i32:", "    x: S%d = %s" % (n, lit), "    y: i32 = x" + ".f"*n + ".a", "    return y"]
    return "\n".join(types + body) + "\n"
FAMILIES.update({"ctchain":ctchain, "cast":castchain, "while":whilenest, "fieldchain":fieldchain})
