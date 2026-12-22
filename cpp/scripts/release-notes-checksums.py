#!/usr/bin/env python3
"""Write or check the SHA-256 table in a GitHub Release body.

Usage:
  release-notes-checksums.py update NOTES_FILE SUMS_FILE
  release-notes-checksums.py check NOTES_FILE SUMS_FILE [--release-json RELEASE_JSON]

`update` replaces the rows of every existing `| File | SHA-256 |` table, or
appends a "SHA-256 checksums" section when the notes have no table. It writes
the updated notes to standard output.

`check` exits with status 1 when the notes have no table, a table does not
match SHA256SUMS.txt, or (with --release-json) an attached release asset does
not match the checksum file.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

SUMS_LINE = re.compile(r"^([0-9a-fA-F]{64}) [ *](.+)$")
SEPARATOR_CELL = re.compile(r"^:?-{3,}:?$")
FENCE_START = re.compile(r"^\s*(`{3,}|~{3,})")
DIGEST = re.compile(r"^[0-9a-f]{64}$")

TABLE_HEADING = "## SHA-256 checksums"
TABLE_HEADER = "| File | SHA-256 |\n| --- | --- |\n"


class NotesError(Exception):
    pass


def load_sums(path: Path) -> list[tuple[str, str]]:
    entries: list[tuple[str, str]] = []
    seen: set[str] = set()
    text = path.read_text(encoding="utf-8")
    for lineno, raw in enumerate(text.splitlines(), 1):
        line = raw.rstrip("\r")
        if not line:
            continue
        match = SUMS_LINE.match(line)
        if not match:
            raise NotesError(
                f"{path}:{lineno}: expected '<64-character sha256>  <file>'"
            )
        digest = match.group(1).lower()
        name = match.group(2)
        if any(char in name for char in "`|") or name != name.strip():
            raise NotesError(f"{path}:{lineno}: unsupported file name in checksum file")
        if name in seen:
            raise NotesError(f"{path}:{lineno}: duplicate entry for {name}")
        seen.add(name)
        entries.append((name, digest))
    if not entries:
        raise NotesError(f"{path}: no checksum entries found")
    return entries


def fenced_mask(lines: list[str]) -> list[bool]:
    """Mark lines inside fenced code blocks so they are not read as tables."""
    mask: list[bool] = []
    fence: tuple[str, int] | None = None
    for line in lines:
        match = FENCE_START.match(line)
        if fence is None:
            if match:
                marker = match.group(1)
                fence = (marker[0], len(marker))
                mask.append(True)
            else:
                mask.append(False)
            continue
        mask.append(True)
        if match:
            marker = match.group(1)
            if (
                marker[0] == fence[0]
                and len(marker) >= fence[1]
                and line.strip() == marker
            ):
                fence = None
    return mask


def split_cells(line: str) -> list[str] | None:
    text = line.strip()
    if not text.startswith("|"):
        return None
    text = text[1:]
    if text.endswith("|"):
        text = text[:-1]
    return [cell.strip() for cell in re.split(r"(?<!\\)\|", text)]


def clean_cell(cell: str) -> str:
    text = cell.strip()
    if len(text) >= 2 and text.startswith("`") and text.endswith("`"):
        text = text[1:-1].strip()
    return text


def header_cell(cell: str) -> str:
    return clean_cell(cell).casefold()


def find_tables(lines: list[str], mask: list[bool]) -> list[tuple[int, int]]:
    """Return (first row, end) line indexes for each File / SHA-256 table."""
    tables: list[tuple[int, int]] = []
    index = 0
    total = len(lines)
    while index < total:
        if mask[index]:
            index += 1
            continue
        cells = split_cells(lines[index])
        if (
            cells is not None
            and len(cells) == 2
            and header_cell(cells[0]) == "file"
            and header_cell(cells[1]) == "sha-256"
            and index + 1 < total
            and not mask[index + 1]
        ):
            separator = split_cells(lines[index + 1])
            if (
                separator is not None
                and len(separator) == 2
                and all(SEPARATOR_CELL.match(cell) for cell in separator)
            ):
                end = index + 2
                while (
                    end < total
                    and not mask[end]
                    and split_cells(lines[end]) is not None
                ):
                    end += 1
                tables.append((index + 2, end))
                index = end
                continue
        index += 1
    return tables


def render_rows(entries: list[tuple[str, str]]) -> list[str]:
    return [f"| `{name}` | `{digest}` |\n" for name, digest in entries]


def parse_rows(lines: list[str], start: int, end: int) -> list[tuple[str, str]]:
    rows: list[tuple[str, str]] = []
    for index in range(start, end):
        cells = split_cells(lines[index])
        if cells is None or len(cells) != 2:
            raise NotesError(
                f"line {index + 1}: checksum table row must have two columns"
            )
        name = clean_cell(cells[0])
        digest = clean_cell(cells[1]).lower()
        if not name or not DIGEST.match(digest):
            raise NotesError(
                f"line {index + 1}: checksum table row needs a file name and a "
                "64-character SHA-256 hash"
            )
        rows.append((name, digest))
    return rows


def replace_rows(
    lines: list[str], start: int, end: int, entries: list[tuple[str, str]]
) -> list[str]:
    prefix = list(lines[:start])
    if prefix and not prefix[-1].endswith(("\n", "\r")):
        prefix[-1] += "\n"
    return prefix + render_rows(entries) + lines[end:]


def update_notes(body: str, entries: list[tuple[str, str]]) -> str:
    lines = body.splitlines(keepends=True)
    tables = find_tables(lines, fenced_mask(lines))
    if not tables:
        section = TABLE_HEADING + "\n\n" + TABLE_HEADER + "".join(render_rows(entries))
        stripped = body.rstrip("\r\n")
        return section if not stripped else stripped + "\n\n" + section

    for start, end in reversed(tables):
        lines = replace_rows(lines, start, end, entries)
    return "".join(lines)


def compare_rows(
    label: str, rows: list[tuple[str, str]], expected: dict[str, str]
) -> None:
    actual: dict[str, str] = {}
    problems: list[str] = []
    for name, digest in rows:
        if name in actual:
            problems.append(f"duplicate row for {name}")
        actual[name] = digest

    for name in sorted(set(expected) - set(actual)):
        problems.append(f"missing row for {name}")
    for name in sorted(set(actual) - set(expected)):
        problems.append(f"extra row for {name}")
    for name in sorted(set(expected) & set(actual)):
        if expected[name] != actual[name]:
            problems.append(
                f"wrong hash for {name}: notes have {actual[name]}, "
                f"SHA256SUMS.txt has {expected[name]}"
            )
    if problems:
        raise NotesError(
            f"{label} does not match SHA256SUMS.txt: " + "; ".join(problems)
        )


def check_notes(body: str, entries: list[tuple[str, str]]) -> int:
    lines = body.splitlines(keepends=True)
    tables = find_tables(lines, fenced_mask(lines))
    if not tables:
        raise NotesError("release notes have no '| File | SHA-256 |' table")

    expected = dict(entries)
    for number, (start, end) in enumerate(tables, 1):
        label = "checksum table" if len(tables) == 1 else f"checksum table {number}"
        compare_rows(label, parse_rows(lines, start, end), expected)
    return len(expected)


def check_release_assets(
    release_json: Path, entries: list[tuple[str, str]], sums_path: Path
) -> None:
    try:
        release = json.loads(release_json.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        raise NotesError(f"{release_json}: invalid JSON: {exc}") from exc
    assets = release.get("assets") if isinstance(release, dict) else None
    if not isinstance(assets, list):
        raise NotesError(f"{release_json}: no release assets list found")
    by_name = {
        asset["name"]: asset
        for asset in assets
        if isinstance(asset, dict) and isinstance(asset.get("name"), str)
    }

    problems: list[str] = []
    for name, digest in entries:
        problems.extend(check_asset(by_name.get(name), name, digest))
    sums_digest = hashlib.sha256(sums_path.read_bytes()).hexdigest()
    problems.extend(
        check_asset(by_name.get("SHA256SUMS.txt"), "SHA256SUMS.txt", sums_digest)
    )
    if problems:
        raise NotesError(
            "release assets do not match SHA256SUMS.txt: " + "; ".join(problems)
        )


def check_asset(asset: dict | None, name: str, digest: str) -> list[str]:
    if asset is None:
        return [f"missing release asset {name}"]
    problems: list[str] = []
    state = asset.get("state")
    if state is not None and state != "uploaded":
        problems.append(f"release asset {name} has state {state}, not uploaded")
    remote = asset.get("digest")
    expected = f"sha256:{digest}"
    if not isinstance(remote, str) or remote.lower() != expected:
        problems.append(
            f"asset digest mismatch for {name}: GitHub has {remote!r}, "
            f"expected {expected!r}"
        )
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    subparsers = parser.add_subparsers(dest="command", required=True)

    update_parser = subparsers.add_parser("update")
    update_parser.add_argument("notes_file", type=Path)
    update_parser.add_argument("sums_file", type=Path)

    check_parser = subparsers.add_parser("check")
    check_parser.add_argument("notes_file", type=Path)
    check_parser.add_argument("sums_file", type=Path)
    check_parser.add_argument("--release-json", type=Path)

    args = parser.parse_args(argv)
    try:
        entries = load_sums(args.sums_file)
        body = args.notes_file.read_text(encoding="utf-8")
        if args.command == "update":
            sys.stdout.write(update_notes(body, entries))
            sys.stdout.flush()
        else:
            count = check_notes(body, entries)
            message = (
                f"Release notes SHA-256 table matches {args.sums_file} "
                f"({count} files)."
            )
            if args.release_json is not None:
                check_release_assets(args.release_json, entries, args.sums_file)
                message += " Attached release assets match too."
            print(message)
    except (NotesError, OSError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
