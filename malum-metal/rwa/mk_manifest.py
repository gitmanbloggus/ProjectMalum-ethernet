import os, re, sys, struct
cap, lldir, out = sys.argv[1:4]
idx = os.path.join(cap, "index.txt")
maps = {}
def name_map(base):
    if base in maps: return maps[base]
    m = {}
    p = os.path.join(lldir, "ll_%s.txt" % base)
    if os.path.exists(p):
        for line in open(p, encoding="utf-8", errors="replace"):
            mm = re.match(r'^!\d+ = !\{ptr addrspace\(2\) @\S+, !"\w+", !"(\w+)", i32 (\d+), i1 (?:true|false)\}', line)
            if mm: m[mm.group(1)] = int(mm.group(2))
    maps[base] = m
    return m
SZ = {"Bool": (1, "B"), "UChar": (1, "B"), "Char": (1, "b"), "UShort": (2, "H"), "Short": (2, "h"), "UInt": (4, "I"), "Int": (4, "i"),
      "Float": (4, "f"), "Half": (2, "H")}
def encode(tname, vals):
    m = re.match(r"([A-Za-z]+?)(\d?)$", tname)
    base, cnt = m.group(1), int(m.group(2) or 1)
    size, fmt = SZ[base]
    b = b""
    for v in vals[:cnt]:
        v = v.strip()
        x = float(v) if fmt == "f" else int(v)
        b += struct.pack("<" + fmt, x)
    return b.hex()
lines_by_pid = []
for line in open(idx, encoding="utf-8", errors="replace"):
    p = line.rstrip("\n").split(" ")
    if len(p) >= 3 and p[1] == "WindowServer": lines_by_pid.append(p)
# n>0 specs: the c lines that follow
specs = {}; psos = []; plain_functions = set(); spec_names = set()
i = 0
while i < len(lines_by_pid):
    p = lines_by_pid[i]
    if p[2] == "spec" and p[3] == "L1":
        kv = dict(x.split("=", 1) for x in p[4:] if "=" in x)
        name, base, n = kv.get("name", "-"), kv["base"], int(kv.get("n", "0"))
        spec_names.add(name)
        if n > 0:
            cs = []
            j = i + 1
            while j < len(lines_by_pid) and len(cs) < n:
                q = lines_by_pid[j]
                if q[2] == "c": cs.append(q)
                elif q[2] in ("spec", "pso") : break
                j += 1
            if len(cs) == n and name not in specs:
                nm = name_map(base)
                args = []
                for q in cs:
                    k = int(q[3]); ix = k if k >= 0 else nm.get(q[6] if len(q) > 6 else "-")
                    if ix is not None: args.append("%d=%s" % (ix, q[5]))
                specs[name] = (base, args)
            elif len(cs) != n:
                print("incomplete c lines for", name, len(cs), n, file=sys.stderr)
    elif len(p) >= 5 and p[2] == "fn" and p[3] == "L1":
        plain_functions.add(p[4])
    elif p[2] == "pso":
        kv = dict(x.split("=", 1) for x in p[3:] if "=" in x)
        v, f = kv.get("v", ""), kv.get("f", "")
        if v.startswith("L1:") and f.startswith("L1:"):
            psos.append((kv["label"], v[3:], f[3:]))
    i += 1
# n==0 specs: their description files
for fn in os.listdir(cap):
    if not (fn.startswith("spec_") and fn.endswith(".txt")): continue
    name = fn[5:-4]
    text = open(os.path.join(cap, fn), encoding="utf-8", errors="replace").read()
    base = None
    for ln in open(idx, encoding="utf-8", errors="replace"):
        if (" spec L1 " in ln) and ("name=%s " % name) in ln:
            base = re.search(r"base=(\S+)", ln).group(1); break
    if base is None: continue
    nm = name_map(base)
    args = []
    for m in re.finditer(r'"(name|index): ([A-Za-z0-9_]+); type: MTLDataType([A-Za-z0-9]+); value: \(([^)]*)\)"', text):
        kind, key, t, v = m.groups()
        ix = int(key) if kind == "index" else nm.get(key)
        if ix is None: continue
        args.append("%d=%s" % (ix, encode(t, v.split(","))))
    specs.setdefault(name, (base, args))
# A PSO can reference a function created without function constants; the capture
# logs those as fn records and has no named spec file for them.
for _, vertex, fragment in psos:
    for name in (vertex, fragment):
        # A specialized function also logs an `fn` line; it is not a plain library function. Its spec
        # line gives the real base function, and an incomplete spec must not become S name name.
        if name in plain_functions and name not in spec_names:
            specs.setdefault(name, (name, []))

res = []
for name, (base, args) in specs.items():
    res.append(("S %s %s %s" % (name, base, " ".join(args))).rstrip())
miss = 0; npso = 0; seen = set()
for lab, v, f in psos:
    if lab in seen: continue
    seen.add(lab)
    pf = os.path.join(cap, "pso_" + re.sub(r"[^A-Za-z0-9_]", "-", lab) + ".txt")
    if v not in specs or f not in specs or not os.path.exists(pf):
        miss += 1; continue
    t = open(pf).read()
    c0 = re.search(r"color 0 fmt=(\d+) blend=(\d+) op=(\d+) aop=(\d+) srgb=(\d+) drgb=(\d+) salpha=(\d+) dalpha=(\d+) mask=(\d+)", t)
    if not c0: miss += 1; continue
    g = c0.groups()
    extra = []
    for m in re.finditer(r"^attr (\d+) fmt=(\d+) off=(\d+) buf=(\d+)", t, re.M):
        extra.append("a%s:%s:%s:%s" % m.groups())
    for m in re.finditer(r"^layout (\d+) stride=(\d+) step=(\d+) rate=(\d+)", t, re.M):
        extra.append("l%s:%s:%s:%s" % m.groups())
    res.append(" ".join(["P %s %s %s %s %s %s %s %s %s %s %s" % (lab, v, f, g[0], g[1], g[2], g[4], g[5], g[6], g[7], g[8])] + extra))
    npso += 1
open(out, "w").write("\n".join(res) + "\n")
print("specs", len(specs), "pipelines", npso, "missing", miss)
