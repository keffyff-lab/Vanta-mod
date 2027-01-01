"""Check the combined Geode archive without executing Android code."""
import json
import sys
import zipfile
from pathlib import Path

with zipfile.ZipFile(sys.argv[1]) as package:
    assert package.testzip() is None
    metadata = json.loads(package.read("mod.json"))
    manifest = json.loads(Path("mod.json").read_text())
    for key in ("id", "version", "geode", "gd"):
        assert metadata[key] == manifest[key], key
    for bits, elf_class, machine in [(32, 1, 40), (64, 2, 183)]:
        name = f"{metadata['id']}.android{bits}.so"
        assert package.namelist().count(name) == 1
        elf = package.read(name)
        assert elf[:6] == b"\x7fELF" + bytes([elf_class, 1]), name
        assert int.from_bytes(elf[16:18], "little") == 3  # ET_DYN
        assert int.from_bytes(elf[18:20], "little") == machine, name
        print(name, len(elf), "bytes OK")
