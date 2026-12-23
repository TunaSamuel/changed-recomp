#!/usr/bin/env python3
"""Write the small synthetic .rvdata fixture used by the tests.

The files contain no data from the real game. They define three 17x13 maps:
ID 9 with an open start at (4,10), ID 10 with dashing disabled, and ID 11 with
event pages that run every known command code once (for `rmvx --sweep`). They
also hold one actor and the fields the loader reads.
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


def audio(cls="RPG::BGM", name=""):
    return object_(cls, [("@name", string(name)), ("@volume", 100), ("@pitch", 100)])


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

    def make_map(name, disable_dashing, autoplay_bgs=False, events=None):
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
                ("@events", hash_(events or [])),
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

    # Map 11: synthetic event pages that run every known command code at
    # least once in a clean state. Every page ends with End (code 0), like a
    # VX command list; code 0 also appears inside a branch, where the
    # interpreter executes it as a no-op.
    def cmd(code, indent=0, *params):
        return object_(
            "RPG::EventCommand",
            [("@code", code), ("@indent", indent), ("@parameters", array(list(params)))],
        )

    def move_command(code=0):
        return object_("RPG::MoveCommand", [("@code", code), ("@parameters", array([]))])

    move_route = object_(
        "RPG::MoveRoute",
        [
            ("@repeat", False),
            ("@skippable", True),
            ("@wait", False),
            ("@list", array([move_command(0)])),
        ],
    )

    def page(commands, trigger=0):
        return object_("RPG::Event::Page", [("@trigger", trigger), ("@list", array(commands))])

    def event(event_id, name, x, y, pages):
        return object_(
            "RPG::Event",
            [
                ("@id", event_id),
                ("@name", string(name)),
                ("@x", x),
                ("@y", y),
                ("@pages", array(pages)),
            ],
        )

    basic_commands = [
        cmd(101, 0, string(""), 0, 0, 2),
        cmd(401, 0, string("Synthetic sweep text.")),
        cmd(108, 0),
        cmd(408, 0, string("a comment line")),
        cmd(241, 0, audio("RPG::BGM", "theme")),
        cmd(242, 0, 0),
        cmd(245, 0, audio("RPG::BGS", "wind")),
        cmd(246, 0, 0),
        cmd(249, 0, audio("RPG::ME", "jingle")),
        cmd(250, 0, audio("RPG::SE", "Open3")),
        cmd(251, 0),
        cmd(121, 0, 1, 1, 0),
        cmd(103, 0, 1, 1),
        cmd(122, 0, 1, 1, 0, 0, 5),
        cmd(123, 0, string("A"), 0),
        cmd(129, 0, 1, 0),
        cmd(134, 0, 0),
        cmd(135, 0, 0),
        cmd(136, 0, 0),
        cmd(203, 0, 0, 0, 4, 10, 2),
        cmd(204, 0, 2, 1, 4),
        cmd(205, 0, 0, move_route),
        cmd(505, 0, move_command(0)),
        cmd(211, 0, 0),
        cmd(212, 0, 0, 0),
        cmd(213, 0, 0, 1),
        cmd(223, 0),
        cmd(224, 0),
        cmd(225, 0, 1, 1, 1, 0),
        cmd(230, 0, 1),
        cmd(231, 0, 1, string("test"), 0, 0, 0, 0, 100, 100, 255, 0),
        cmd(232, 0, 1, 0, 0, 0, 0, 0, 100, 100, 255, 0, 0, 0),
        cmd(233, 0, 1, 0),
        cmd(234, 0, 1, None, 0, 0),
        cmd(235, 0, 1),
        cmd(236, 0, 1, 1, 0, 0),
        cmd(322, 0, 1, string("Tester"), 0, string(""), 0),
        cmd(352, 0),
        cmd(355, 0, string("p 1")),
        cmd(655, 0, string("# script line")),
        cmd(214, 0),
        cmd(0, 0),
    ]
    choice_commands = [
        cmd(102, 0, array([string("Yes"), string("No")]), 2),
        cmd(402, 0, 0, string("Yes")),
        cmd(101, 1, string(""), 0, 0, 2),
        cmd(401, 1, string("You chose yes.")),
        cmd(0, 1),
        cmd(402, 0, 1, string("No")),
        cmd(0, 1),
        cmd(403, 0),
        cmd(0, 1),
        cmd(404, 0),
        cmd(0, 0),
    ]
    branch_commands = [
        cmd(111, 0, 0, 1, 0),          # switch 1 is OFF: true in a clean state
        cmd(122, 1, 2, 2, 0, 0, 7),
        cmd(0, 1),
        cmd(411, 0),
        cmd(122, 1, 3, 3, 0, 0, 8),
        cmd(0, 1),
        cmd(412, 0),
        cmd(111, 0, 0, 1, 1),          # switch 1 is ON: false in a clean state
        cmd(122, 1, 6, 6, 0, 0, 1),
        cmd(0, 1),
        cmd(411, 0),
        cmd(122, 1, 7, 7, 0, 0, 2),
        cmd(0, 1),
        cmd(412, 0),
        cmd(0, 0),
    ]
    loop_commands = [
        cmd(118, 0, string("top")),
        cmd(112, 0),
        cmd(122, 1, 5, 5, 1, 0, 1),   # variable 5 += 1
        cmd(111, 1, 1, 5, 0, 5, 1),   # if variable 5 >= 5
        cmd(113, 2),                  # break loop
        cmd(412, 1),
        cmd(413, 0),
        cmd(119, 0, string("after")),
        cmd(122, 0, 8, 8, 0, 0, 1),
        cmd(118, 0, string("after")),
        cmd(122, 0, 9, 9, 0, 0, 2),
        cmd(0, 0),
    ]
    transfer_commands = [
        cmd(201, 0, 0, 11, 4, 10, 2),
        cmd(0, 0),
    ]
    fade_commands = [
        cmd(221, 0),
        cmd(222, 0),
        cmd(354, 0),
        cmd(0, 0),
    ]
    sweep_events = [
        (1, event(1, "Commands", 2, 2, [page(basic_commands),
                                         page([cmd(230, 0, 1), cmd(0, 0)])])),
        (2, event(2, "Choices", 4, 2, [page(choice_commands)])),
        (3, event(3, "Branches", 6, 2, [page(branch_commands)])),
        (4, event(4, "Loop", 8, 2, [page(loop_commands)])),
        (5, event(5, "Transfer", 10, 2, [page(transfer_commands)])),
        (6, event(6, "Fades and title", 12, 2, [page(fade_commands)])),
    ]
    map11 = make_map("Command Sweep", False, events=sweep_events)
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
            [
                (9, map_info(9, "Test Room", 1)),
                (10, map_info(10, "No Dash Room", 2)),
                (11, map_info(11, "Command Sweep", 3)),
            ]
        ),
        "Map009.rvdata": map9,
        "Map010.rvdata": map10,
        "Map011.rvdata": map11,
        "System.rvdata": system,
    }


def main():
    out = Path(__file__).resolve().parent
    for name, value in build().items():
        (out / name).write_bytes(b"\x04\x08" + value)


if __name__ == "__main__":
    main()
