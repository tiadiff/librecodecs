"""Generates files of other programs that have a picture in them, and that the tests cannot make themselves:

- preview.clip is stored like a file of Clip Studio Paint: a database with a picture in it.
- comic.cb7 is an archive of 7-Zip with four files. Its first page is red, and the others are blue.

The files are committed, so running this script is only needed to change them.

Requirements: only Python, and for the archive the tar.exe of Windows
"""

import sqlite3
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path

FOLDER = Path(__file__).parent


def make_clip() -> bytes:
    picture = (FOLDER / "picture-half.png").read_bytes()
    database = sqlite3.connect(":memory:")
    database.execute("PRAGMA page_size = 1024")  # so that the picture needs many pages
    database.execute("CREATE TABLE Canvas (MainId INTEGER PRIMARY KEY, Name TEXT)")
    database.execute("CREATE TABLE CanvasPreview (MainId INTEGER PRIMARY KEY, ImageType INTEGER, ImageData BLOB)")
    database.executemany("INSERT INTO Canvas (Name) VALUES (?)", [("canvas %d" % i,) for i in range(50)])
    database.execute("INSERT INTO CanvasPreview VALUES (1, 1, ?)", (picture,))
    database.commit()
    content = database.serialize()
    head = b"CSFCHUNK" + struct.pack(">QQ", 0, 0) + b"CHNKSQLi" + struct.pack(">Q", len(content))
    return head + content


def make_png(color: bytes, size: int) -> bytes:
    def part(name: bytes, content: bytes) -> bytes:
        return struct.pack(">I", len(content)) + name + content + struct.pack(">I", zlib.crc32(name + content))

    rows = (b"\0" + color * size) * size
    header = struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + part(b"IHDR", header) + part(b"IDAT", zlib.compress(rows, 0)) + part(b"IEND", b"")


def make_comic() -> bytes:
    red = make_png(b"\xff\0\0", 16)
    blue = make_png(b"\0\0\xff", 16)
    files = {"page 10.png": blue, "ComicInfo.xml": b"<ComicInfo/>", "page 2.png": red, "page 3.png": blue}
    with tempfile.TemporaryDirectory() as folder:
        for name, content in files.items():
            (Path(folder) / name).write_bytes(content)
        target = Path(folder) / "comic.cb7"
        subprocess.run(
            ["C:/Windows/System32/tar.exe", "--format=7zip", "-cf", str(target), "-C", folder, *files], check=True
        )
        return target.read_bytes()


def main() -> None:
    for name, make in (("preview.clip", make_clip), ("comic.cb7", make_comic)):
        target = FOLDER / name
        target.write_bytes(make())
        print(f"{target.name:28} {target.stat().st_size:8,} bytes")


if __name__ == "__main__":
    main()
