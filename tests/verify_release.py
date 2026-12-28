"""Verify a published Grand Aster bundle against its machine code and model bank."""
import argparse
import hashlib
import plistlib
import struct
from pathlib import Path

# Hashes of the executable instruction sections of the performance-qualified
# Windows trial 19 and Mac trial 20. Signing and version metadata live outside.
RC6_CODE = {
    "windows-vst": "507d990554adb850b539ca22ec1b8d9d9893bdd0702cbcd086bc048e0581b4c3",
    "mac-au": "43508e4675f8201f8fbf28f77b078823bd639bcc1f44d2d77f4bf870c6f03360",
    "mac-vst": "07adb599ef8b3510f313d16a2dbbc89c21a77284b3161e2062065df5cdfbceb3",
}


# RC7 and RC8 check the text section on Mac and Windows, and the complete stripped ELF
# on Linux. Independent local builds may differ with compiler and SDK versions.
RC7_CODE = {
    "windows-vst": "ae549af02831aeeb536ecb78d4e8fe028ae8f8bacff1a501d42507ee3d6846ad",
    "mac-au": "09d0e4b65e873ad9b45dc43a066d27fd5399e06858ce0929a5be05f74ea051a5",
    "mac-vst": "19a43c4eb17ac6589689af7e17570dce1fb8cc7fa7d0bc73805b68bf62d36d21",
    "linux-x86_64": "d64667b07d7ddb36d1d4d41f6e4dcacaf3d8afb4046147e8f84022aa506b6181",
    "linux-aarch64": "a5121baa272863f40fbfac04b1d28369a97a96ad0d59184a0d8589fe9e81d0c4",
}

CODE = {
    "windows-vst": "20f0d8d2b8ae6f501fc485351b7623722acd1d6002bb280bdf8fd2cf5636d278",
    "mac-au": "d88b6f48fba6c290e0563faab0f8d812660308c9d4464f163f547c7014f22cc7",
    "mac-vst": "c9979cd532ddc0c58a75c6f737f4305a0b059d8adb07df85935d42e002af9792",
    "linux-x86_64": "73c9004dfe5e9ca10572276513124db28d3deb297f99481c6548a72533646aeb",
    "linux-aarch64": "b127b2c776a446343dd72cfe6999a246b4b854ab412f9d2a0449af9f12fd7df6",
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


def verify(platform, bundle, rc=8):
    contents = bundle / "Contents"
    expected_code = {6: RC6_CODE, 7: RC7_CODE, 8: CODE}[rc]
    if platform not in expected_code:
        raise ValueError(f"No RC{rc} reference for {platform}")
    if platform.startswith("linux-"):
        arch = platform.split("-", 1)[1]
        data = (contents / f"{arch}-linux/GrandAster.so").read_bytes()
        code = data
    else:
        windows = platform == "windows-vst"
        executable = contents / ("x86_64-win/GrandAster.vst3" if windows else "MacOS/GrandAster")
        data = executable.read_bytes()
        code = instructions(data, windows)
    if hashlib.sha256(code).hexdigest() != expected_code[platform]:
        raise ValueError(f"{platform} differs from its release machine code")
    build = {6: 260, 7: 261, 8: 262}[rc]
    if platform == "mac-au":
        info = plistlib.loads((contents / "Info.plist").read_bytes())
        if (info["CFBundleVersion"], info["AudioComponents"][0]["version"]) != (str(build), build):
            raise ValueError("Wrong Audio Unit build")
    elif f"0.1.0-rc.{rc}\0".encode() not in data:
        raise ValueError("Wrong VST3 version")
    if platform == "mac-vst" and rc >= 7:
        info = plistlib.loads((contents / "Info.plist").read_bytes())
        if (info["CFBundleVersion"], info["CFBundleIdentifier"]) != (
                str(build), "io.github.avrutskiy.GrandAster.vst3"):
            raise ValueError("Wrong Mac VST3 build")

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
    print(f"{platform}: machine code, version and model data verified")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("platform", choices=CODE)
    parser.add_argument("bundle", type=Path)
    versions = parser.add_mutually_exclusive_group()
    for rc in (6, 7):
        versions.add_argument(f"--rc{rc}", dest="rc", action="store_const", const=rc,
                              help=f"use the archived RC{rc} reference")
    parser.set_defaults(rc=8)
    args = parser.parse_args()
    verify(args.platform, args.bundle, args.rc)
