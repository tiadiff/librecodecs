BEFORE = 'A3-removed'
AFTER = 'P0-programs'
TAKE = True

"""What is different between two photographs, and which of it has to do with LibreCodec."""
checks = machine.checks
if TAKE:
    checks.snapshot(machine, AFTER)
lines, restless = checks.compare_registry(RESULTS, BEFORE, AFTER)
ours = [line for line in lines if any(part.lower() in line.lower() for part in checks.OUR_CLASSES) or "librecodec" in line.lower()]
print(f"{BEFORE} -> {AFTER}: {len(lines)} differences, {len(ours)} of them name LibreCodec; {restless} left out")
(RESULTS / f"registry {BEFORE} to {AFTER}.txt").write_text("\n".join(lines), "utf-8")
for bits in (64, 32):
    changes = checks.compare_associations(RESULTS, BEFORE, AFTER, bits)
    kinds = {}
    for extension, what, was, now in changes:
        kinds.setdefault((what, was, now), []).append(extension)
    print(f"\n{bits} bits: {len(changes)} other associations")
    for (what, was, now), extensions in sorted(kinds.items(), key=lambda item: -len(item[1])):
        print(f"  {what}: [{was[:110]}] => [{now[:110]}]  {len(extensions)}: {' '.join(extensions[:60])}")
