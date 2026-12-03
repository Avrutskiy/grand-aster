"""Verify an RC6 distribution bundle against the qualified instrument and bank."""
import argparse
import hashlib
import plistlib
import struct
from pathlib import Path

# Hashes of the executable instruction sections of the performance-qualified
# Windows trial 19 and Mac trial 20. Signing and version metadata live outside.
CODE = {
    "windows-vst": "507d990554adb850b539ca22ec1b8d9d9893bdd0702cbcd086bc048e0581b4c3",
    "mac-au": "43508e4675f8201f8fbf28f77b078823bd639bcc1f44d2d77f4bf870c6f03360",
    "mac-vst": "07adb599ef8b3510f313d16a2dbbc89c21a77284b3161e2062065df5cdfbceb3",
}


def instructions(data, windows):
    if windows:
        start, = struct.unpack_from("<I", data, 60)
        if data[start:start + 6] != b"PE\0\0\x64\x86":
            raise ValueError("Expected Windows x64 module")
        count, = struct.unpack_from("<H", data, start + 6)
        optional, = struct.unpack_from("<H", data, start + 20)
        for i in range(count):
            name, size, _, raw_size, offset = struct.unpack_from(
                "<8s4I", data, start + 24 + optional + i * 40)
            if name.rstrip(b"\0") == b".text" and size <= raw_size:
                return data[offset:offset + size]
    else:
        if struct.unpack_from("<II", data) != (0xfeedfacf, 0x0100000c):
            raise ValueError("Expected Apple Silicon Mach-O")
        count, = struct.unpack_from("<I", data, 16)
        start = 32
        for _ in range(count):
            command, length = struct.unpack_from("<II", data, start)
            if command == 0x19:  # LC_SEGMENT_64
                sections, = struct.unpack_from("<I", data, start + 64)
                for i in range(sections):
                    name, segment, _, size, offset = struct.unpack_from(
                        "<16s16sQQI", data, start + 72 + 80 * i)
                    if (segment.rstrip(b"\0"), name.rstrip(b"\0")) == (b"__TEXT", b"__text"):
                        return data[offset:offset + size]
            start += length
    raise ValueError("Missing executable instruction section")


def verify(platform, bundle):
    contents = bundle / "Contents"
    windows = platform == "windows-vst"
    executable = contents / ("x86_64-win/GrandAster.vst3" if windows else "MacOS/GrandAster")
    data = executable.read_bytes()
    if hashlib.sha256(instructions(data, windows)).hexdigest() != CODE[platform]:
        raise ValueError(f"{platform} differs from its performance-qualified machine code")
    if platform == "mac-au":
        info = plistlib.loads((contents / "Info.plist").read_bytes())
        if (info["CFBundleVersion"], info["AudioComponents"][0]["version"]) != ("260", 260):
            raise ValueError("Wrong Audio Unit build")
    elif b"0.1.0-rc.6\0" not in data:
        raise ValueError("Wrong VST3 version")

    manifest = Path(__file__).resolve().parents[1] / "model.sha256"
    for line in manifest.read_text().splitlines():
        expected, path = line.split()
        if path.startswith("assets/"):
            resource = contents / "Resources" / Path(path).name
            payload = resource.read_bytes()
        else:
            resource = manifest.parent / path
            payload = resource.read_bytes()
            if payload not in data:
                raise ValueError(f"Missing embedded model input: {path}")
        if hashlib.sha256(payload).hexdigest() != expected:
            raise ValueError(f"Wrong model resource: {resource.name}")
    print(f"{platform}: qualified instructions, RC6 version and model data verified")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("platform", choices=CODE)
    parser.add_argument("bundle", type=Path)
    args = parser.parse_args()
    verify(args.platform, args.bundle)
