#!/usr/bin/env python3
"""A capture of a race (src/replay_capture.h) with other ground under the cars, for tests/tree_replay.

    ground_capture.py <in.fzr> <out.fzr> --ground dirt|snow [--tyres 1.18]

Every surface of hard ground (OffRoadness 0) gets the friction numbers of Dirt, or of snow as the converter of the GT4
courses writes it, and --tyres as the factor of src/course_tyres.h. So the cars of a race on asphalt stand on loose
ground at the start of the frame, and the lifted and the native physics run on it. The file holds the memory of the
game: never part of a commit or a report.
"""
import argparse
import struct

PAGE, TABLE, SURFACES, SIZE = 4096, 0x520D48, 28, 0xA4
FIRST, LAST = 0x44, 0x7C            # FrictionScale .. TorqueScale
SCALE, OFF_ROAD, DRIEST, WETTEST = 0x44, 0x4C, 0x54, 0x58
STORED = 2


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("source")
    p.add_argument("target")
    p.add_argument("--ground", choices=("dirt", "snow"), required=True)
    p.add_argument("--tyres", type=float, default=1.0)
    a = p.parse_args()
    data = bytearray(open(a.source, "rb").read())
    magic, header, state, ram, contig, entries = struct.unpack_from("<6I", data)
    if data[:4] != b"FZR1":
        raise SystemExit("not a capture")
    kinds = header + state * entries
    first = kinds + (ram + contig) // PAGE
    stored = lambda page: first + PAGE * data[kinds:kinds + page].count(STORED)
    at = {}

    def place(address):
        page = address // PAGE
        if page not in at:
            if data[kinds + page] != STORED:
                raise SystemExit("the surface table is not in this capture")
            at[page] = stored(page)
        return at[page] + address % PAGE

    def get(surface, field):
        return struct.unpack("<f", bytes(data[place(TABLE + surface * SIZE + field + i)] for i in range(4)))[0]

    loose = [get(1, f) for f in range(FIRST, LAST, 4)]
    if a.ground == "snow":
        loose[(SCALE - FIRST) // 4] = 0.70
        loose[(DRIEST - FIRST) // 4] = loose[(WETTEST - FIRST) // 4] = 14.0
    loose[0] *= a.tyres
    changed = [s for s in range(SURFACES) if get(s, OFF_ROAD) == 0]
    for s in changed:
        for k, value in enumerate(loose):
            for i, byte in enumerate(struct.pack("<f", value)):
                data[place(TABLE + s * SIZE + FIRST + 4 * k + i)] = byte
    open(a.target, "wb").write(data)
    print("%s: %d surfaces are %s now, FrictionScale %.3f" % (a.target, len(changed), a.ground, loose[0]))


if __name__ == "__main__":
    main()
