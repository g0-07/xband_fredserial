# Serial driver for XBAND (xband_fredserial)

FredSerial lets an XBAND modem cartridge for the *Sega Genesis* talk over a plain serial line instead of a phone line: 2400 baud, 8N1, two wires and ground. It is a small patch for the ROM of your own cartridge and only takes the place of the modem driver, everything else stays as it was.

- [fredserial.bps](fredserial.bps) – the patch
- [Prepare the cartridge](docs/cartridge-mod.md) – where to solder the wires, with photos
- `src`, `tools`, `tests` – source code of the driver

**Status:** logins and matches between two boxes work in an emulator. It has not been tested on a real cartridge yet.

****
### How to use:

1. Make a dump of the ROM in your own cartridge, for example with [xband_sak](https://github.com/g0-07/xband_sak) and an Everdrive. It has to be version 1.0:

    - Size: 524,288 bytes
    - SHA-1: `1c36068a61253fead129e0299db110b7a6a37cdf`

2. Apply `fredserial.bps` with a BPS patcher, for example [Flips](https://github.com/Alcaro/Flips). The patch does not fit any other ROM version.

3. Check the result:

    - Size: 524,288 bytes
    - SHA-1: `698838b001bcc2e9ccc989571cee2e70978e3c9c`

4. [Prepare the cartridge](docs/cartridge-mod.md) and flash the result.

5. Clear the memory of the cartridge, for example by restoring a file of 65,536 zero bytes with xband_sak. The box remembers where the functions of its driver are, and the patch moves them. Code names and mail are gone afterwards. This is needed once, also if you used the first version of this patch: from now on the functions stay in place.

There is no ROM in this repository. Please use your own dump and don't pass on patched ROMs.

What answers at the other end of the line, a server or a second box, is not part of this project.

****
### On the wire:

- A box that calls another one announces itself with the byte `AE`.
- A packet is `00`, payload, CRC (two bytes, high byte first), `10 03`. Every `10` before the closing `10 03` is sent twice.
- The CRC is CRC-16/CCITT over the leading `00` and the payload, start value `FFFF`, sent inverted.
- During a match the games send their own bytes without packets.

****
### Build it yourself:

Needs Python 3 and Docker.

```
python tools/build.py <your ROM dump>
sh tests/run.sh
```

The first command compiles the driver and writes the patch and the patched ROM to `build`. The second one tests the driver on the PC.

****
### License

Released under the MIT License (see LICENSE).

Unofficial hobby project. Not affiliated with or endorsed by Catapult Entertainment.
XBAND is a trademark of its respective owner. No XBAND firmware or other Catapult code is included.
