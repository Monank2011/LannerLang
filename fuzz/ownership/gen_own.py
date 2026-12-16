import random, os, json, sys
random.seed(int(sys.argv[1])); N=int(sys.argv[2]); OUT=sys.argv[3]
os.makedirs(OUT, exist_ok=True)
HEAD = """consume(xs: []i64) i64:
    return xs.len() as i64

bump(v: &mut i64) void:
    v = v + 1

view_first(xs: []i64) i64:
    w: View[i64] = xs[0:1]
    return w[0]

Box[data: []i64]

main() i32:
"""
def stmts(rng):
    body = ["    xs: []i64 = []i64.new()", "    xs.push(1)", "    x: i64 = 1"]
    names = {"view": False, "box": False}
    n = rng.randint(4, 9)
    for k in range(n):
        c = rng.randrange(12)
        if c == 0: body.append(f"    xs.push({rng.randint(2,9)})")
        elif c == 1: body.append(f"    print(consume(xs))")
        elif c == 2: body.append("    xs = []i64.new()")
        elif c == 3 and not names["view"]:
            body.append("    v: View[i64] = xs[0:1]"); names["view"]=True
        elif c == 4 and names["view"]: body.append("    print(v[0])")
        elif c == 5: body.append("    bump(&mut x)")
        elif c == 6: body.append("    print(x)")
        elif c == 7 and not names["box"]:
            body.append("    b = Box[data: xs]"); names["box"]=True
        elif c == 8 and names["box"]: body.append("    print(b.data.len() as i64)")
        elif c == 9: body.append("    print(xs.len() as i64)")
        elif c == 10: body.append(f"    print(view_first(xs))")
        else: body.append(f"    print({rng.randint(0,9)})")
    body.append("    return 0")
    return "\n".join(body)+"\n"
for i in range(N):
    rng=random.Random(i*7919+int(sys.argv[1]))
    open(os.path.join(OUT,f"own{i:03d}.lan"),"w").write(HEAD+stmts(rng))
print("generated", N)
