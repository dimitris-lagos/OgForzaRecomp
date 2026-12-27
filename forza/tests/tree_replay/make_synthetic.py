"""
A capture made by hand for the replay test, for when there is none of a race.

  make_synthetic.py --xbe <default.xbe> --out <file.fzr> [--ram-mb 64] [--cases 12] [--seed 1]

The memory is the title's image as the loader leaves it (its own constants and
tables) and data in the layout the functions read; the registers are those of a
call of one function, some cases of each. It holds the title's image: the file
goes to a build directory, never into a commit.

It proves that the test works, and it finds plain mistakes. What the title really
passes only a capture of a race shows (src/replay_capture.h).
"""
import argparse
import math
import random
import struct

PAGE = 4096
KERNEL_THUNKS_KEY = 0x5B6D40B6         # retail; the thunk address in the header is XORed with it
KERNEL_VA = 0xFE000000                 # the runtime's address of import slot 0
STACK_LO, STACK_HI = 0x00680000, 0x006C0000
FS = 0x006F0000                        # the thread's block: +0x24 interrupt level, +0x28 thread
DATA = 0x00700000
STATE = struct.Struct("<12I3i5I8d32I8Q")
HEADER = struct.Struct("<16I")
RETURN = 0x00012345                    # any address: nothing returns through it


class Memory:
    def __init__(self, size):
        self.b = bytearray(size)
        self.next = DATA

    def u32(self, va, *values):
        struct.pack_into("<%dI" % len(values), self.b, va, *[v & 0xFFFFFFFF for v in values])

    def f32(self, va, *values):
        struct.pack_into("<%df" % len(values), self.b, va, *values)

    def get(self, va):
        return struct.unpack_from("<I", self.b, va)[0]

    def getf(self, va):
        return struct.unpack_from("<f", self.b, va)[0]

    def new(self, size):
        va = self.next
        self.next = (va + size + 0xFF) & ~0xFF
        return va


def load_xbe(m, path):
    with open(path, "rb") as f:
        d = f.read()

    def w(at):
        return struct.unpack_from("<I", d, at)[0]
    if d[:4] != b"XBEH":
        raise SystemExit("%s is no executable of the console" % path)
    base, sections = w(0x104), w(0x120) - w(0x104)
    m.b[base:base + w(0x108)] = d[:w(0x108)]
    for i in range(w(0x11C)):
        _, va, vsize, raw, rsize = struct.unpack_from("<5I", d, sections + 0x38 * i)
        n = min(vsize, rsize)
        m.b[va:va + n] = d[raw:raw + n]
    thunks, slot = w(0x158) ^ KERNEL_THUNKS_KEY, 0
    while m.get(thunks + 4 * slot):
        m.u32(thunks + 4 * slot, KERNEL_VA + 4 * slot)
        slot += 1


def bits(f):
    return struct.unpack("<I", struct.pack("<f", f))[0]


def tyres(m, r, call):
    car, table = m.new(0x2000), m.new(0x400)
    for k in range(4):
        v = r.uniform(-3, 3)
        for i, at in enumerate((0x1128, 0x1400, 0x16D8, 0x19B0)):
            m.u32(car + at, table + 0x100 * i)
            m.f32(table + 0x100 * i + 4 * k, v)
    m.f32(car + 0xCB4, r.uniform(-2, 2))
    m.f32(car + 0xC60, r.uniform(-2, 2))
    m.u32(car + 0xC68, r.randrange(2))
    for f in (0x000DD220, 0x000DD290, 0x000DD320):
        call(f, car)


def line(m, r, call):
    race, track, the_line, laps = m.new(0x100), m.new(0x100), m.new(0x40), m.new(7 * 0x8000)
    lap, ring = r.randrange(500, 3500), 220
    m.u32(race, track)
    m.u32(race + 0x10, lap)
    m.u32(race + 0x24, r.randrange(lap))
    m.u32(race + 0x30, r.randrange(ring))
    m.u32(race + 0x70, laps + 6 * 0x8000)
    m.u32(race + 0x98, ring)
    m.u32(race + 0xBC, ring)
    m.u32(race + 0xC0, ring // 11)
    m.u32(the_line, 0x4C8D58, lap, race)   # the class's method table
    for i, at in enumerate((0x30, 0x44, 0x58, 0x6C, 0x80, 0x94)):
        m.u32(track + at, laps + 0x8000 * i)
    m.f32(laps, *[r.uniform(-900, 900) for _ in range(6 * 0x2000)])
    m.f32(laps + 6 * 0x8000, *[r.uniform(-1, 1) for _ in range(0x2000)])
    for _ in range(4):
        w = m.get(race + 0x24) + r.randrange(-30, 230)
        call(0x00250B60, race, w)
        call(0x002515A0, race, w)
        call(0x00243F30, the_line, w)
        call(0x00243F70, the_line, m.new(12), w)
        call(0x00243E80, the_line, m.new(12), w, 0)
        call(0x00244030, the_line, r.randrange(lap), m.new(12))


def triangle(m, r, call):
    poly, v, point = m.new(0x40), m.new(36), m.new(12)
    c = [[r.uniform(-3, 3) for _ in range(3)] for _ in range(3)]
    e = [[c[i + 1][k] - c[i][k] for k in range(3)] for i in range(2)]
    n = [e[0][1] * e[1][2] - e[0][2] * e[1][1], e[0][2] * e[1][0] - e[0][0] * e[1][2],
         e[0][0] * e[1][1] - e[0][1] * e[1][0]]
    size = math.sqrt(sum(x * x for x in n)) or 1.0
    m.u32(poly + 4, v, v + 12, v + 24)
    m.f32(poly + 0x10, *[x / size for x in n])
    m.b[poly + 1] = r.randrange(8)
    m.f32(v, *(c[0] + c[1] + c[2]))
    m.f32(point, *[r.uniform(-2, 2) for _ in range(3)])
    call(0x000F20C0, 0, poly, point, bits(r.uniform(0, 2)))


def interface(m, r, call):
    # the leader of up to 12 drivers
    game, drivers = m.new(0x100), m.new(0xC00)
    order = m.new(48)
    m.u32(game + 0x1C, order)
    m.u32(game + 0x28, r.randrange(1, 13))
    for i in range(12):
        m.u32(order + 4 * i, drivers + 0x100 * i)
        m.u32(drivers + 0x100 * i + 0x14, r.randrange(5))
        m.u32(drivers + 0x100 * i + 0xBC, r.randrange(9))
    call(0x000AF920, game)
    # a texture handle: resident
    handle, table = m.new(4), m.get(0x5D9A44)
    if not table:
        table = m.new(0x100)
        m.u32(0x5D9A44, table)
        for i in range(64):
            t = m.new(0x20)
            m.u32(table + 4 * i, t)
            m.u32(t + 8, 1)
            m.u32(t + 0x10, r.getrandbits(32))
    m.u32(handle, r.randrange(1, 65))
    call(0x001D1650, handle)
    # the box around a car's parts
    model, count = m.new(0x1000), r.randrange(1, 40)
    parts = m.new(4 * count)
    m.u32(model + 0x970, parts)
    m.u32(model + 0x978, count)
    for i in range(count):
        p = m.new(0x100)
        m.u32(parts + 4 * i, p)
        m.b[p + 9] = 1
        m.f32(p + 0x68, *[r.uniform(-300, 300) for _ in range(6)])
    call(0x001FA140, model, m.new(12), m.new(12))
    call(0x00207C30, 0, m.new(16), r.getrandbits(32))


def random_number(m, r, call):
    if not m.get(0x5EBD84):            # the C library's block of a thread without one of its own
        block = m.new(0x88)
        m.u32(0x5EBD84, block)
        m.u32(block + 0x14, r.getrandbits(32))
    call(0x002F9026, 0)


def main():
    ap = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    ap.add_argument("--xbe", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--ram-mb", type=int, default=64)
    ap.add_argument("--cases", type=int, default=12)
    ap.add_argument("--seed", type=int, default=1)
    args = ap.parse_args()

    size = args.ram_mb << 20
    m, r, states = Memory(size), random.Random(args.seed), []
    load_xbe(m, args.xbe)
    m.u32(FS + 4, m.new(0x40))
    m.u32(FS + 0x28, m.new(0x100))

    def call(root, ecx, *stack):
        # upwards: what a call leaves below its stack hits only calls already made
        esp = STACK_LO + 0x4000 + 0x200 * len(states)
        if esp + 0x400 > STACK_HI:
            raise SystemExit("too many cases for the stack")
        m.u32(esp, RETURN, *stack)
        regs = [root, 0x55555555, ecx, 0x55555556, 0x11111111, 0x22222222, 0x33333333, 0x44444444, esp, 0x44444444, FS, 0x202]
        states.append(STATE.pack(*(regs + [1, 0, 0] + [0x007F, 0, 0x1F80, 0x007F, 0x1F80] + [0.0] * 8 + [0] * 32 + [0] * 8)))

    for _ in range(args.cases):
        tyres(m, r, call)
        triangle(m, r, call)
        interface(m, r, call)
        random_number(m, r, call)
    for _ in range(3):
        line(m, r, call)

    kinds, stored = bytearray(2 * size // PAGE), []
    for p in range(size // PAGE):
        page = m.b[p * PAGE:(p + 1) * PAGE]
        kinds[p] = 2 if any(page) else 1
        if kinds[p] == 2:
            stored.append(bytes(page))
    kinds[0] = 0                       # address 0 is nobody's
    for p in range(size // PAGE, len(kinds)):
        kinds[p] = 1
    with open(args.out, "wb") as f:
        f.write(HEADER.pack(0x31525A46, HEADER.size, STATE.size, size, size, len(states), STACK_LO, STACK_HI, 0,
                            len(stored), 0, 0, 0, 0, 0, 0))
        f.write(b"".join(states))
        f.write(kinds)
        f.write(b"".join(stored))
    print("%d calls, %d MB stored" % (len(states), len(stored) * PAGE >> 20))


if __name__ == "__main__":
    main()
