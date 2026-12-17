"""Union of rwa manifests: S (specialisation) and P (pipeline) lines keyed by name; later files win."""
import sys
old, new, out = sys.argv[1:4]
entries = {}
new_pipes = []
for i, path in enumerate((old, new)):
    for line in open(path, encoding="utf-8"):
        p = line.split(" ", 2)
        key = (p[0], p[1]) if len(p) > 1 else (line,)
        if i == 1 and key[0] == "P" and key not in entries:
            new_pipes.append(key[1])
        entries[key] = line if line.endswith("\n") else line + "\n"
lines = list(entries.values())
# S lines first, so every P finds its specialisations
lines.sort(key=lambda ln: 0 if ln.startswith("S ") else 1)
open(out, "w", encoding="utf-8").writelines(lines)
print("S", sum(ln.startswith("S ") for ln in lines), "P", sum(ln.startswith("P ") for ln in lines),
      "new pipelines:", new_pipes)
