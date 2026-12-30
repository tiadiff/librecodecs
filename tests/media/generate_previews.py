"""Generates preview.clip, which is stored like a file of Clip Studio Paint: a database with a picture in it.

The other files with previews are made by the tests themselves. The file is committed, so running this script is only
needed to change it.

Requirements: only Python
"""

import sqlite3
import struct
from pathlib import Path

FOLDER = Path(__file__).parent


def main() -> None:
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
    target = FOLDER / "preview.clip"
    target.write_bytes(head + content)
    print(f"{target.name:28} {target.stat().st_size:8,} bytes")


if __name__ == "__main__":
    main()
