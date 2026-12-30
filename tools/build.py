"""Build the FredSerial driver into a dump of the original XBAND ROM.

  python tools/build.py <dump of the XBAND 1.0 ROM> [output folder]

Writes fredserial.bin (the whole ROM: private, never hand it out) and
fredserial.bps (only our own bytes plus references into the user's dump).
Needs Docker for the 68000 compiler.

Copyright (c) 2026 g0-07, MIT License (see LICENSE)
"""
import hashlib
import re
import struct
import subprocess
import sys
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
ROM_SHA1 = "1c36068a61253fead129e0299db110b7a6a37cdf"
ROM_BASE = 0x200000
CODE = 0x4416                        # the modem driver in the original, up to 0x7132
CODE_LIMIT = 0x5200                  # system patch 80 knows return addresses from here on
TABLE, TABLE_END = 0x3F3E, 0x43EE    # where it registers its functions, 20 bytes each
# The box keeps the addresses of these functions in its battery memory, also when
# the ROM is replaced. So they are jumps at the start whose places never change.
JUMPS = CODE
DRIVER = JUMPS + (TABLE_END - TABLE) // 20 * 4
IMAGE = "fredserial-m68k"

FUNCTIONS = {                        # selector: our function
    0xFC: "init", 0xFD: "connect_async", 0xFE: "listen_sync", 0xFF: "connect_async",
    0x100: "listen_async", 0x101: "hang_up", 0x102: "line_idle", 0x103: "take_error",
    0x104: "send_sync", 0x105: "send_async", 0x106: "get_error", 0x108: "packets_off",
    0x109: "deliver", 0x10B: "line_get", 0x10C: "line_put", 0x10D: "line_can_send",
    0x10E: "line_has_byte", 0x10F: "test_call", 0x110: "line_read", 0x111: "line_write",
    0x112: "packets_on", 0x113: "packets_off", 0x114: "set_error", 0x11E: "answer",
    0x11F: "incoming_call", 0x123: "timer_expired", 0x136: "login_script",
}


def compile_driver(out):
    if subprocess.run(["docker", "image", "inspect", IMAGE], capture_output=True).returncode:
        subprocess.run(["docker", "build", "-t", IMAGE, "-"], check=True, input=(
            b"FROM debian:bookworm-slim\n"
            b"RUN apt-get update && apt-get install -y --no-install-recommends "
            b"gcc-m68k-linux-gnu binutils-m68k-linux-gnu\n"))
    flags = ("-m68000 -mshort -mpcrel -Os -ffreestanding -fno-pic -fomit-frame-pointer -ffixed-a5 "
             "-fno-builtin --param=min-pagesize=0 -fno-toplevel-reorder -Wall -Wextra -Wno-unused-parameter -Werror")
    script = (f"m68k-linux-gnu-gcc {flags} -c /src/driver.c -o /tmp/d.o && "
              f"m68k-linux-gnu-ld -Ttext={ROM_BASE + DRIVER:#x} -e init /tmp/d.o -o /out/driver.elf && "
              "m68k-linux-gnu-size -A /out/driver.elf > /out/size.txt && "
              "m68k-linux-gnu-objcopy -O binary /out/driver.elf /out/driver.bin && "
              "m68k-linux-gnu-nm /out/driver.elf > /out/driver.sym && "
              "m68k-linux-gnu-objdump -d /out/driver.elf > /out/driver.lst")
    subprocess.run(["docker", "run", "--rm", "-v", f"{HERE / 'src'}:/src:ro", "-v", f"{out}:/out",
                    IMAGE, "sh", "-c", script], check=True)
    symbols = {n: int(a, 16) - ROM_BASE for a, _, n in
               re.findall(r"^(\w+) (\w) (\w+)$", (out / "driver.sym").read_text(), re.M)}
    size = (out / "size.txt").read_text()
    if re.search(r"^\.(data|bss|got)\S*\s+[1-9]", size, re.M):
        raise SystemExit("the driver must not have variables of its own:\n" + size)
    return (out / "driver.bin").read_bytes(), symbols


def install(rom, code, symbols):
    if len(code) > CODE_LIMIT - DRIVER:
        raise SystemExit(f"driver too big: {len(code)}")
    rom = bytearray(rom)
    rom[DRIVER:DRIVER + len(code)] = code   # the unused rest of the modem driver stays as it is
    count, at = 0, TABLE
    while at < TABLE_END:            # pea function(pc); move.l #selector:manager,-(a7)
        pea, _, push, selector, manager = struct.unpack_from(">5H", rom, at)
        if (pea, push, manager) != (0x487A, 0x2F3C, 0x10):
            raise SystemExit(f"unexpected code at {at:#x}")
        jump = JUMPS + 4 * count
        target = symbols[FUNCTIONS.get(selector, "nothing")]
        struct.pack_into(">Hh", rom, jump, 0x6000, target - (jump + 2))   # bra.w
        struct.pack_into(">h", rom, at + 2, jump - (at + 2))
        count, at = count + 1, at + 20
    print(f"driver {len(code)} bytes of {CODE_LIMIT - DRIVER}, {count} functions registered")
    return bytes(rom)


def number(n):
    out = bytearray()
    while True:
        out.append(n & 0x7F | (0x80 if n < 0x80 else 0))
        n >>= 7
        if not n:
            return bytes(out)
        n -= 1


def bps(source, target):
    """Same-offset patch: only copies in place and literal bytes."""
    out = bytearray(b"BPS1" + number(len(source)) + number(len(target)) + number(0))
    at, literal = 0, 0
    while at < len(target):
        same, end = source[at] == target[at], at
        while end < len(target) and (source[end] == target[end]) == same:
            end += 1
        out += number((end - at - 1) << 2 | (0 if same else 1))
        if not same:
            out += target[at:end]
            literal += end - at
        at = end
    out += struct.pack("<II", zlib.crc32(source), zlib.crc32(target))
    out += struct.pack("<I", zlib.crc32(out))
    print(f"patch {len(out)} bytes, {literal} of them new data")
    return bytes(out)


def main():
    rom = Path(sys.argv[1]).read_bytes()
    out = Path(sys.argv[2] if len(sys.argv) > 2 else HERE / "build").resolve()
    out.mkdir(parents=True, exist_ok=True)
    if hashlib.sha1(rom).hexdigest() != ROM_SHA1:
        raise SystemExit("this is not the XBAND 1.0 ROM")
    code, symbols = compile_driver(out)
    new = install(rom, code, symbols)
    (out / "fredserial.bin").write_bytes(new)
    (out / "fredserial.bps").write_bytes(bps(rom, new))
    print("ROM sha1", hashlib.sha1(new).hexdigest())


main()
