
machine.checks.snapshot(machine, "A0-clean")
for file in sorted((RESULTS / "A0-clean").iterdir()):
    print(file.name, file.stat().st_size)
entries = machine.checks.read_registry(RESULTS, "A0-clean")
print(len(entries), "entries")
associations = machine.checks.read_associations(RESULTS, "A0-clean")
print(len(associations), "types;", sum(1 for item in associations.values() if item["Thumbnails"]), "with thumbnails")
