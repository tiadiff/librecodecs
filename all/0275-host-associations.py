BEFORE = 'P0-programs'
AFTER = 'P3-removed'
TAKE = False

"""Which program opens a type and which one draws its thumbnail, before and after, with the names of the components."""
checks = machine.checks
if TAKE:
    checks.snapshot(machine, AFTER)
entries = checks.read_registry(RESULTS, AFTER)
names = {}
for (path, name), (kind, value) in entries.items():
    parts = path.split("\\")
    if name == "(default)" and len(parts) >= 2 and parts[-2].upper() == "CLSID" and value:
        names.setdefault(parts[-1].upper(), value)
def label(text):
    return f"{names.get(text.upper(), '?')} {text[:9]}" if text.startswith("{") else text[:110]
for bits in (64, 32):
    changes = checks.compare_associations(RESULTS, BEFORE, AFTER, bits)
    kinds = {}
    for extension, what, was, now in changes:
        kinds.setdefault((what, was, now), []).append(extension)
    print(f"\n#### {BEFORE} -> {AFTER}, {bits} bits: {len(changes)} associations")
    for (what, was, now), extensions in sorted(kinds.items(), key=lambda item: (item[0][0], -len(item[1]))):
        print(f"  {what}: [{label(was)}] => [{label(now)}]  {len(extensions)}: {' '.join(extensions[:45])}")
# Who draws what now, except for the thumbnails that are ours and those of Windows for photos and films.
now = checks.read_associations(RESULTS, AFTER, 64)
owners = {}
for extension, entry in now.items():
    if entry["Thumbnails"]:
        owners.setdefault(entry["Thumbnails"].upper(), []).append(extension)
print(f"\n#### {AFTER}: who draws thumbnails")
for owner, extensions in sorted(owners.items(), key=lambda item: -len(item[1])):
    print(f"  {label(owner)}: {len(extensions)}: {' '.join(sorted(extensions)[:70])}")
