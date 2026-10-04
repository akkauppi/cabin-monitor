#!/usr/bin/env python3
"""Restore a SQLite SQL export into a separate local database and compare all rows.

This is a local integrity check, not a remote D1 restore test. The source database
must be offline/a consistent snapshot. Never point it at a running gateway or D1
emulator database. Output contains table counts and digests, never source rows.
"""
import argparse
import hashlib
import json
from pathlib import Path
import sqlite3
import tempfile


def fingerprint(db):
    result = {}
    tables = [row[0] for row in db.execute("SELECT name FROM sqlite_schema WHERE type='table' AND name NOT LIKE 'sqlite_%' AND name NOT LIKE '_cf_%' ORDER BY name")]
    for table in tables:
        quoted = '"' + table.replace('"', '""') + '"'
        rows = [json.dumps(row, sort_keys=True, default=lambda value: {"hex": value.hex()}) for row in db.execute(f"SELECT * FROM {quoted}")]
        result[table] = {"rows": len(rows), "sha256": hashlib.sha256("\n".join(sorted(rows)).encode()).hexdigest()}
    return result


def verify(source):
    original = sqlite3.connect(source.as_uri() + "?mode=ro", uri=True)
    if original.execute("PRAGMA integrity_check").fetchone()[0] != "ok":
        raise RuntimeError("Source integrity check failed")
    exported = "\n".join(original.iterdump())
    expected = fingerprint(original)
    with tempfile.TemporaryDirectory(prefix="cabin-restore-") as directory:
        restored = sqlite3.connect(Path(directory) / "restored.sqlite3")
        restored.executescript(exported)
        if restored.execute("PRAGMA integrity_check").fetchone()[0] != "ok":
            raise RuntimeError("Restored integrity check failed")
        if restored.execute("PRAGMA foreign_key_check").fetchall():
            raise RuntimeError("Restored foreign keys invalid")
        actual = fingerprint(restored)
        if actual != expected:
            raise RuntimeError("Restored data differ from source")
        restored.close()
    original.close()
    return {"environment": "local sqlite3 export/restore into separate temporary database", "result": "pass", "tables": expected, "remote_restore": "pending"}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.source.resolve()), indent=2))
