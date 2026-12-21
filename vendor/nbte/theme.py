"""Colour themes for the HMI: read and patch the colour registry of the head unit.

    python3 -m nbte.theme list REGISTRY.pbc
    python3 -m nbte.theme apply REGISTRY.pbc THEME.json --out PATCHED.pbc

The HMI takes most text and accent colours from colorregistry.pbc files (protocol buffers):
/opt/hmi/ID5/data/ro/common/widget/colorregistry.pbc for the whole interface and
/opt/hmi/ID5/data/ro/bmw/<theme>/widget/colorregistry.pbc for the home tile colours. Each entry is a name and a
colour (field 3, fixed32: the bytes are alpha, red, green, blue). A few entries hold a rule instead (field 4): colours
chosen by day or night and by touch or controller input; each colour constant of a rule is listed as Name/1, Name/2,
... in file order. Some names are older than the colours they hold (COLOR_YELLOW_ENTERTAINMENT_TILE is blue): trust
`list`, not the name.

A theme is a JSON object {"colours": {"Name": "#RRGGBB" or "#RRGGBBAA", ...}}. `apply` rewrites only the four colour
bytes of the named entries, in place, so the file keeps its size and every other byte: the owner's own file is the
input and no stock file is needed in the repository. Names a registry does not have are reported and skipped (one
theme serves both files); a theme that matches nothing is an error.

Writing the result to a car is a separate step that follows backup, write, sha256 read-back, rollback.
"""
import argparse
import json
import re
import sys

WIRE_VARINT, WIRE_FIXED64, WIRE_BYTES, WIRE_FIXED32 = 0, 1, 2, 5
FIELD_ENTRY, FIELD_KEY, FIELD_NAME, FIELD_COLOUR, FIELD_RULE = 1, 1, 2, 3, 4
# A colour constant inside a rule: a 5-byte message holding field 4 as fixed32.
RULE_CONSTANT = b"\x0a\x05\x25"
COLOUR_PATTERN = re.compile(r"^#?([0-9A-Fa-f]{6})([0-9A-Fa-f]{2})?$")


class RegistryError(ValueError):
    """The file is not a colour registry this module understands."""


def read_varint(data, offset):
    """Decodes a protobuf varint at offset; returns (value, offset after it)."""
    value, shift = 0, 0
    while True:
        if offset >= len(data):
            raise RegistryError("varint runs past the end at %d" % offset)
        byte = data[offset]
        offset += 1
        value |= (byte & 0x7F) << shift
        if not byte & 0x80:
            return value, offset
        shift += 7


def fields(data, start, end):
    """Yields (field number, wire type, value start, value end) for each field of a message in data[start:end]."""
    offset = start
    while offset < end:
        tag, offset = read_varint(data, offset)
        number, wire = tag >> 3, tag & 7
        if wire == WIRE_VARINT:
            _, after = read_varint(data, offset)
        elif wire == WIRE_FIXED64:
            after = offset + 8
        elif wire == WIRE_FIXED32:
            after = offset + 4
        elif wire == WIRE_BYTES:
            length, offset = read_varint(data, offset)
            after = offset + length
        else:
            raise RegistryError("wire type %d at %d" % (wire, offset))
        if after > end:
            raise RegistryError("field %d runs past its message at %d" % (number, offset))
        yield number, wire, offset, after
        offset = after


def entry_name(data, start, end):
    """The name inside an entry's key message, or None."""
    for number, wire, value_start, value_end in fields(data, start, end):
        if number == FIELD_KEY and wire == WIRE_BYTES:
            for inner, inner_wire, name_start, name_end in fields(data, value_start, value_end):
                if inner == FIELD_NAME and inner_wire == WIRE_BYTES:
                    return data[name_start:name_end].decode("utf-8", "replace")
    return None


def rule_constants(data, start, end):
    """Offsets of the colour constants inside a rule (field 4 value data[start:end])."""
    offsets, offset = [], data.find(RULE_CONSTANT, start, end)
    while offset >= 0 and offset + len(RULE_CONSTANT) + 4 <= end:
        offsets.append(offset + len(RULE_CONSTANT))
        offset = data.find(RULE_CONSTANT, offset + len(RULE_CONSTANT) + 4, end)
    return offsets


def entries(data):
    """Lists the registry as (name, colour offset or None) in file order; the colour is 4 bytes, see colour_at.

    Rule colours come as (Name/1, offset), (Name/2, offset), ...; a rule without constants as (Name, None).
    """
    found = []
    for number, wire, start, end in fields(data, 0, len(data)):
        if number != FIELD_ENTRY or wire != WIRE_BYTES:
            raise RegistryError("top-level field %d is not an entry" % number)
        name = entry_name(data, start, end)
        if name is None:
            raise RegistryError("entry at %d has no name" % start)
        colour, constants = None, []
        for inner, inner_wire, value_start, value_end in fields(data, start, end):
            if inner == FIELD_COLOUR and inner_wire == WIRE_FIXED32:
                colour = value_start
            elif inner == FIELD_RULE and inner_wire == WIRE_BYTES:
                constants = rule_constants(data, value_start, value_end)
        if constants and colour is None:
            found += [("%s/%d" % (name, index), offset) for index, offset in enumerate(constants, 1)]
        else:
            found.append((name, colour))
    return found


def colour_at(data, offset):
    """The colour stored at offset as #RRGGBBAA (the file holds alpha first)."""
    alpha, red, green, blue = data[offset:offset + 4]
    return "#%02X%02X%02X%02X" % (red, green, blue, alpha)


def colour_bytes(value):
    """The four file bytes (alpha, red, green, blue) of an RRGGBBAA value."""
    return bytes([value & 0xFF, value >> 24, (value >> 16) & 0xFF, (value >> 8) & 0xFF])


def parse_colour(text):
    """'#RRGGBB' or '#RRGGBBAA' (alpha defaults to opaque) -> the 32-bit RRGGBBAA value."""
    match = COLOUR_PATTERN.match(text.strip())
    if not match:
        raise ValueError("not a colour: %r (want #RRGGBB or #RRGGBBAA)" % text)
    return int(match.group(1) + (match.group(2) or "FF"), 16)


def apply_theme(data, colours):
    """Returns (patched bytes, names applied, names the registry lacks or holds without a colour)."""
    patched = bytearray(data)
    offsets = {name: offset for name, offset in entries(data) if offset is not None}
    applied, missing = [], []
    for name, text in colours.items():
        value = parse_colour(text)
        if name not in offsets:
            missing.append(name)
            continue
        patched[offsets[name]:offsets[name] + 4] = colour_bytes(value)
        applied.append(name)
    return bytes(patched), applied, missing


def load_theme(path):
    """The name -> colour map of a theme file."""
    with open(path, encoding="utf-8") as handle:
        theme = json.load(handle)
    colours = theme.get("colours") if isinstance(theme, dict) else None
    if not isinstance(colours, dict):
        raise ValueError("%s: no \"colours\" object" % path)
    return colours


def main(argv=None):
    """Command line: list a registry, or apply a theme to it."""
    parser = argparse.ArgumentParser(prog="nbte theme", description="Read and patch the HMI colour registry.")
    commands = parser.add_subparsers(dest="command", required=True)
    listing = commands.add_parser("list", help="every entry with its colour")
    listing.add_argument("registry")
    applying = commands.add_parser("apply", help="write a copy with the theme's colours")
    applying.add_argument("registry")
    applying.add_argument("theme")
    applying.add_argument("--out", required=True)
    args = parser.parse_args(argv)
    with open(args.registry, "rb") as handle:
        data = handle.read()
    if args.command == "list":
        for name, offset in entries(data):
            print("%-50s %s" % (name, colour_at(data, offset) if offset is not None else "(no colour)"))
        return 0
    patched, applied, missing = apply_theme(data, load_theme(args.theme))
    for name in missing:
        print("skipped: %s (not a colour in this registry)" % name, file=sys.stderr)
    if not applied:
        print("nothing applied: no name of the theme is in %s" % args.registry, file=sys.stderr)
        return 1
    with open(args.out, "wb") as handle:
        handle.write(patched)
    print("%d colours applied -> %s" % (len(applied), args.out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
