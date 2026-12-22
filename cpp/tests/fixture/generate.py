#!/usr/bin/env python3
"""Write the small synthetic .rvdata fixture used by the tests.

The files contain no data from the real game. They define two 17x13 maps: ID 9
with an open start at (4,10), and ID 10 with dashing disabled. They also hold
one actor and the fields the loader reads.
"""
from pathlib import Path
import struct


def fixnum(n):
    if n == 0:
        return b"\x00"
    if 0 < n < 123:
        return bytes([n + 5])
    if -123 <= n < 0:
        return bytes([(n - 5) & 0xFF])
    if n > 0:
        for size in (1, 2, 3, 4):
            if n < (1 << (8 * size)):
                return bytes([size]) + n.to_bytes(size, "little")
    else:
        for size in (1, 2, 3, 4):
            if n >= -(1 << (8 * size - 1)):
                return bytes([256 - size]) + (n & ((1 << (8 * size)) - 1)).to_bytes(size, "little")
    raise ValueError(n)


def symbol(name):
    data = name.encode("utf-8")
    return b":" + fixnum(len(data)) + data


def string(value):
    data = value.encode("utf-8")
    return b'"' + fixnum(len(data)) + data


def array(items):
    return b"[" + fixnum(len(items)) + b"".join(encode(v) for v in items)


def hash_(pairs):
    return b"{" + fixnum(len(pairs)) + b"".join(encode(k) + encode(v) for k, v in pairs)


def object_(cls, fields):
    out = b"o" + symbol(cls) + fixnum(len(fields))
    for key, value in fields:
        out += symbol(key) + encode(value)
    return out


def table(dim, x, y=0, z=0):
    count = x if dim == 1 else x * y if dim == 2 else x * y * z
    payload = struct.pack("<iiiii", dim, x, y, z, count) + b"\x00\x00" * count
    return b"u" + symbol("Table") + fixnum(len(payload)) + payload


def encode(value):
    if value is None:
        return b"0"
    if value is True:
        return b"T"
    if value is False:
        return b"F"
    if isinstance(value, int):
        return b"i" + fixnum(value)
    if isinstance(value, bytes):
        return value
    raise TypeError(type(value))


def audio(cls="RPG::BGM"):
    return object_(cls, [("@name", string("")), ("@volume", 100), ("@pitch", 100)])


def build():
    actor = object_(
        "RPG::Actor",
        [
            ("@id", 1),
            ("@name", string("Tester")),
            ("@character_name", string("Tester")),
            ("@character_index", 0),
            ("@face_name", string("")),
            ("@face_index", 0),
        ],
    )
    def map_info(map_id, name, order):
        return object_(
            "RPG::MapInfo",
            [
                ("@id", map_id),
                ("@name", string(name)),
                ("@parent_id", 0),
                ("@order", order),
                ("@expanded", False),
                ("@scroll_x", 0),
                ("@scroll_y", 0),
            ],
        )

    def make_map(name, disable_dashing, autoplay_bgs=False):
        return object_(
            "RPG::Map",
            [
                ("@display_name", string(name)),
                ("@tileset_id", 1),
                ("@width", 17),
                ("@height", 13),
                ("@scroll_type", 0),
                ("@encounter_step", 30),
                ("@disable_dashing", disable_dashing),
                ("@data", table(3, 17, 13, 3)),
                ("@events", hash_([])),
                ("@autoplay_bgm", False),
                ("@bgm", audio()),
                ("@autoplay_bgs", autoplay_bgs),
                ("@bgs", audio("RPG::BGS")),
                ("@parallax_name", string("")),
                ("@parallax_show", False),
                ("@parallax_loop_x", False),
                ("@parallax_loop_y", False),
                ("@parallax_sx", 0),
                ("@parallax_sy", 0),
            ],
        )

    map9 = make_map("Test Room", False)
    # Map 10 autoplays an empty BGS name: like the game's maps with autoplay_bgs
    # and no track, the empty-name play stops the previous map's BGS loop.
    map10 = make_map("No Dash Room", True, True)
    system = object_(
        "RPG::System",
        [
            ("@game_title", string("Synthetic Smoke Fixture")),
            ("@version_id", 1),
            ("@party_members", array([1])),
            ("@start_map_id", 9),
            ("@start_x", 4),
            ("@start_y", 10),
            ("@switches", array([])),
            ("@variables", array([])),
            # The map has no tiles, so one zero flag is enough for tile ID 0.
            ("@passages", table(1, 1)),
            ("@title_bgm", audio()),
            (
                "@terms",
                object_(
                    "RPG::System::Terms",
                    [
                        ("@new_game", string("New Game")),
                        ("@continue", string("Continue")),
                        ("@shutdown", string("Quit")),
                    ],
                ),
            ),
        ],
    )
    return {
        "Actors.rvdata": array([None, actor]),
        "Animations.rvdata": array([None]),
        "CommonEvents.rvdata": array([None]),
        "MapInfos.rvdata": hash_(
            [(9, map_info(9, "Test Room", 1)), (10, map_info(10, "No Dash Room", 2))]
        ),
        "Map009.rvdata": map9,
        "Map010.rvdata": map10,
        "System.rvdata": system,
    }


def main():
    out = Path(__file__).resolve().parent
    for name, value in build().items():
        (out / name).write_bytes(b"\x04\x08" + value)


if __name__ == "__main__":
    main()
