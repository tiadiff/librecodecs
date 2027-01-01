
checks = machine.checks
for stage in ("F0-none", "F1-0.15.0", "F2-fixed"):
    if not (RESULTS / stage / "registry.gz").exists():
        print(stage, "missing")
        continue
    entries = checks.read_registry(RESULTS, stage)
    for list_name in ("MediaSources", "Transforms"):
        for root in ("HKCU\\Software", "HKLM\\SOFTWARE"):
            place = (root + "\\Classes\\MediaFoundation\\" + list_name + "\\Preferred").lower()
            print(stage, root[:4], list_name, sum(1 for path, name in entries if path.lower() == place and name))
