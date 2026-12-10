#!/usr/bin/env python3
import argparse, glob, os, re, subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(ROOT)

ap = argparse.ArgumentParser()
ap.add_argument("--verify", action="store_true")
ap.add_argument("--builddir")
args = ap.parse_args()

lines = [l.strip() for l in open("makefile.burn_rules", encoding="latin-1") if l.strip() and not l.lstrip().startswith("#")]
obj_bases = sorted(set(re.findall(r"\b([\w-]+)\.o\b", re.sub(r"\\\s*\n", " ", "\n".join(lines)))))

disk = {}
for r, _, fs in os.walk("src"):
    for fn in fs:
        st, ex = os.path.splitext(fn)
        if ex in (".cpp", ".c"):
            disk.setdefault(st, []).append(os.path.join(r, fn).replace("\\", "/"))

def meson_text():
    return "\n".join(open(p, encoding="utf-8").read() for p in ["meson.build"] + glob.glob("src/**/meson.build", recursive=True))

mtext = meson_text()
in_meson = lambda st: bool(re.search(rf"['\"/](?:.*/)?{re.escape(st)}\.(?:cpp|c)['\"]", mtext))

CATALOGS = {
    "cpu": ("src/cpu/meson.build", "src/cpu", "libcpu.a.p"),
    "snd": ("src/burn/snd/meson.build", "src/burn/snd", "libburn_snd.a.p"),
    "dev": ("src/burn/devices/meson.build", "src/burn/devices", "libburn_devices.a.p"),
}

src_comps = {}
obj_comps = {}
comp_srcs = {}

def add_src(kind, rel, comps):
    _, sdir, lib = CATALOGS[kind]
    path = f"{sdir}/{rel}"
    src_comps.setdefault(path, set()).update(comps)
    obj_comps.setdefault(f"{lib}/{rel.replace('/', '_')}.o", set()).update(comps)
    for c in comps:
        comp_srcs.setdefault(c, []).append(path)

for kind, (mb, _, _) in CATALOGS.items():
    text = open(mb, encoding="utf-8").read()
    for m in re.finditer(r"^\s*'([\w-]+)':\s*\{[^{}]*?'sources':\s*\[([^\]]*)\]", text, re.M | re.S):
        comp_srcs.setdefault(m.group(1), [])
        for s in re.findall(r"'([^']+\.(?:cpp|c))'", m.group(2)):
            add_src(kind, s, {m.group(1)})
    if kind == "snd":
        flags = {}
        for m in re.finditer(r"^if (.+?)\n(.*?)^endif", text, re.M | re.S):
            comps = set()
            for n in re.findall(r"snd_(\w+)_enable", m.group(1)):
                comps |= ({n} if n in comp_srcs else set()) | flags.get(n, set())
            body = m.group(2).split("\nelse")[0]
            for s in re.findall(r"'([^']+\.(?:cpp|c))'", body):
                add_src(kind, s, comps)
            for f in re.findall(r"snd_(\w+)_enable\s*=\s*true", body):
                flags.setdefault(f, set()).update(comps)

def find_builddir():
    if args.builddir:
        if not os.path.isdir(os.path.join(args.builddir, "src/burn/drv/libburn_drv.a.p")):
            raise SystemExit(f"{args.builddir}: no compiled driver objects (src/burn/drv/libburn_drv.a.p)")
        return args.builddir
    cands = [d for d in glob.glob("build*") if os.path.isdir(os.path.join(d, "src/burn/drv/libburn_drv.a.p"))]
    return max(cands, key=lambda d: os.path.getmtime(os.path.join(d, "src/burn/drv/libburn_drv.a.p")), default=None)

bdir = find_builddir()
if bdir:
    print(f"Using build directory: {bdir}")

_nm_cache = {}
def nm(path, defined):
    key = (path, defined)
    if key not in _nm_cache:
        out = subprocess.run(["nm", "--defined-only" if defined else "-u", path], capture_output=True, text=True).stdout
        if defined:
            _nm_cache[key] = {p[2] for p in (l.split() for l in out.splitlines()) if len(p) == 3 and p[1] in "TDBRGSC"}
        else:
            _nm_cache[key] = {l.split()[-1] for l in out.splitlines() if l.strip()}
    return _nm_cache[key]

sym_objs = None
uncatalogued = {}
def symbol_map():
    global sym_objs
    if sym_objs is None:
        sym_objs = {}
        for _, sdir, lib in CATALOGS.values():
            for o in glob.glob(os.path.join(bdir, sdir, lib, "*.o")):
                for s in nm(o, True):
                    sym_objs.setdefault(s, set()).add(f"{lib}/{os.path.basename(o)}")
    return sym_objs

def obj_path(key):
    lib = key.split("/")[0]
    sdir = next(d for _, d, l in CATALOGS.values() if l == lib)
    return os.path.join(bdir, sdir, key)

def needs_from_objects(objs, who=""):
    smap, need, seen, todo = symbol_map(), [], set(), list(objs)
    while todo:
        o = todo.pop()
        for s in nm(o, False):
            for key in smap.get(s, ()):
                if key in seen:
                    continue
                seen.add(key)
                comps = obj_comps.get(key) or ({"m68000"} if "m68kops" in key else None)
                if comps:
                    need.append(frozenset(comps))
                    if len(comps) == 1:
                        todo.append(obj_path(key))
                elif not os.path.basename(key).startswith("joyprocess."):
                    uncatalogued.setdefault(key, set()).add(who)
    return need

def demangled_deps(grp, fn):
    op = os.path.join(bdir or "", "src/burn/drv/libburn_drv.a.p", f"{grp}_{fn}.o")
    if not bdir or not os.path.exists(op):
        return None
    return needs_from_objects([op], fn)

own_srcs = {c: [s for s in srcs if len(src_comps[s]) == 1] for c, srcs in comp_srcs.items()}
hmap = {}
for c, srcs in own_srcs.items():
    for h in {f"{c}.h", f"{c}_intf.h", f"burn_{c}.h"} | {os.path.splitext(os.path.basename(s))[0] + sfx for s in srcs for sfx in (".h", "_intf.h")}:
        hmap.setdefault(h, set()).add(c)

def includes(path):
    return re.findall(r'#include\s+"([^"]+)"', open(path, encoding="latin-1").read())

def header_deps(path):
    need, seen, todo = set(), set(), [path]
    while todo:
        for h in includes(todo.pop()):
            for c in hmap.get(os.path.basename(h), ()):
                if c not in seen:
                    seen.add(c)
                    need.add(c)
                    todo += [s for s in own_srcs.get(c, []) if os.path.exists(s)]
    return sorted(need)

def report_uncatalogued():
    for key, users in sorted(uncatalogued.items()):
        print(f"[MISSING] {', '.join(sorted(users))} use(s) {key} (from {bdir}), which no catalog entry builds: "
              f"add its component, then list it for these drivers")
    return bool(uncatalogued)

def pick(alternatives, listed):
    chosen = set(listed)
    for alt in sorted(alternatives, key=len):
        if not alt & chosen:
            chosen.add(sorted(alt)[0])
    return sorted(chosen - set(listed))

if args.verify:
    if not bdir:
        raise SystemExit("No build directory with compiled drivers found (use --builddir).")
    issues = checked = 0
    for mb in sorted(glob.glob("src/burn/drv/*/meson.build")):
        grp = os.path.basename(os.path.dirname(mb))
        for m in re.finditer(r"^\s*'(d_[^']+\.(?:cpp|c))':\s*\[([^\]]*)\]", open(mb, encoding="utf-8").read(), re.M):
            fn, listed = m.group(1), set(re.findall(r"'([^']+)'", m.group(2)))
            need = demangled_deps(grp, fn)
            if need is None:
                continue
            checked += 1
            miss = pick(need, listed)
            if miss:
                issues += 1
                print(f"[MISSING] {mb} -> '{fn}' needs {miss}")
    bad = report_uncatalogued()
    print(f"Checked {checked} compiled drivers: {issues} missing linker dependencies.")
    raise SystemExit(1 if issues or bad else 0)

def add_entry(fp, fn, line):
    s = open(fp, encoding="utf-8").read()
    start = s.find("drivers = {")
    end = s.find("\n}", start) + 1
    idx = end
    for m in re.finditer(r"^    '(d_[^']+)':", s[start:end], re.M):
        if m.group(1) > fn:
            idx = start + m.start()
            break
    open(fp, "w", encoding="utf-8").write(s[:idx] + line + s[idx:])

added = 0
for st in obj_bases:
    if in_meson(st):
        continue
    for norm in disk.get(st, []):
        fn, ddir = os.path.basename(norm), os.path.dirname(norm)
        if norm.startswith("src/burn/drv/") and fn.startswith("d_"):
            mb = os.path.join(ddir, "meson.build")
            if os.path.exists(mb) and f"'{fn}'" not in open(mb, encoding="utf-8").read():
                need = demangled_deps(os.path.basename(ddir), fn)
                deps = pick(need, []) if need is not None else header_deps(norm)
                add_entry(mb, fn, f"    '{fn}': [{', '.join(repr(x) for x in deps)}],\n")
                print(f"Added {fn} -> {mb}: {deps}")
                added += 1

mtext = meson_text()
missing, nosrc = [], []
for st in obj_bases:
    if in_meson(st):
        continue
    paths = [p for p in disk.get(st, []) if not (p.startswith("src/burn/drv/") and os.path.basename(p).startswith("d_"))]
    if not disk.get(st):
        nosrc.append(st)
    for p in paths:
        cat = next((mb for mb, sdir, _ in CATALOGS.values() if p.startswith(sdir + "/")), "the meson.build of its directory")
        missing.append(f"[MISSING] {p}: in makefile.burn_rules, not in any meson.build (add it to {cat})")

for m in missing:
    print(m)
if report_uncatalogued():
    missing.append("uncatalogued")
if nosrc:
    print(f"[NOTE] no C/C++ source for: {', '.join(nosrc)} (asm or generated, not checked)")
if added:
    print(f"Added {added} driver(s). Build, then run with --verify to check their component lists against the objects.")
if missing:
    raise SystemExit(1)
if not added:
    print("Meson is 100% in sync with makefile.burn_rules!")
