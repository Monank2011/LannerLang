import random, os, sys
seed=int(sys.argv[1]); N=int(sys.argv[2]); OUT=sys.argv[3]
os.makedirs(OUT, exist_ok=True)
LAN_HEAD = """consume(xs: []i64) i64:
    return xs.len() as i64

bump(v: &mut i64) void:
    v = v + 1

view_first(xs: []i64) i64:
    w: View[i64] = xs[0:1]
    return w[0]

Box[data: []i64]

main() i32:
"""
RS_HEAD = """#![allow(unused)]
fn consume(xs: Vec<i64>) -> i64 { xs.len() as i64 }
fn bump(v: &mut i64) { *v = *v + 1; }
fn view_first(xs: Vec<i64>) -> i64 { let w: &[i64] = &xs[0..1]; w[0] }
struct Box_ { data: Vec<i64> }
fn main() {
"""
def program(rng):
    lan=["    xs: []i64 = []i64.new()", "    xs.push(1)", "    x: i64 = 1"]
    rs=["    let mut xs: Vec<i64> = Vec::new();", "    xs.push(1);", "    let mut x: i64 = 1;"]
    names={"view":False,"box":False}
    for k in range(rng.randint(4,9)):
        c=rng.randrange(12)
        if c==0:
            v=rng.randint(2,9); lan.append(f"    xs.push({v})"); rs.append(f"    xs.push({v});")
        elif c==1:
            lan.append("    print(consume(xs))"); rs.append("    println!(\"{}\", consume(xs));")
        elif c==2:
            lan.append("    xs = []i64.new()"); rs.append("    xs = Vec::new();")
        elif c==3 and not names["view"]:
            names["view"]=True; lan.append("    v: View[i64] = xs[0:1]"); rs.append("    let v: &[i64] = &xs[0..1];")
        elif c==4 and names["view"]:
            lan.append("    print(v[0])"); rs.append("    println!(\"{}\", v[0]);")
        elif c==5:
            lan.append("    bump(&mut x)"); rs.append("    bump(&mut x);")
        elif c==6:
            lan.append("    print(x)"); rs.append("    println!(\"{}\", x);")
        elif c==7 and not names["box"]:
            names["box"]=True; lan.append("    b = Box[data: xs]"); rs.append("    let b = Box_ { data: xs };")
        elif c==8 and names["box"]:
            lan.append("    print(b.data.len() as i64)"); rs.append("    println!(\"{}\", b.data.len() as i64);")
        elif c==9:
            lan.append("    print(xs.len() as i64)"); rs.append("    println!(\"{}\", xs.len() as i64);")
        elif c==10:
            lan.append("    print(view_first(xs))"); rs.append("    println!(\"{}\", view_first(xs));")
        else:
            n=rng.randint(0,9); lan.append(f"    print({n})"); rs.append(f"    println!(\"{{}}\", {n});")
    lan.append("    return 0"); 
    return "\n".join(lan)+"\n", "\n".join(rs)+"\n}\n"
for i in range(N):
    rng=random.Random(seed*100003+i)
    lan,rs=program(rng)
    open(os.path.join(OUT,f"c{i:03d}.lan"),"w").write(LAN_HEAD+lan)
    open(os.path.join(OUT,f"c{i:03d}.rs"),"w").write(RS_HEAD+rs)
print("generated",N)
