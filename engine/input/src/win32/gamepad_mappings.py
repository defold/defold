"""Index the exact unconverted Windows database rows, including for previous Bob assets."""

import sys
from pathlib import Path

import dlib


def main(database, output):
    # Bob stores GUID, name and the original bindings verbatim for these rows.
    # The symbolic xinput alias has a dedicated conversion and never uses this table.
    rows = (line.strip() for line in database.read_text(encoding="utf-8").splitlines())
    hashes = sorted({dlib.dmHashBuffer64(row.encode("utf-8")) for row in rows
                     if ",platform:Windows," in row and not row.startswith(("#", "xinput,"))})
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text("".join(f"0x{value:016x}ULL,\n" for value in hashes), encoding="utf-8")


if __name__ == "__main__":
    main(Path(sys.argv[1]), Path(sys.argv[2]))
