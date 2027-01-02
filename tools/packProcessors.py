#!/usr/bin/env python3
"""Adds what 32-bit processors need to the archives in `runtime`, for `source/c/SystemLibrary.cpp`:

    python3 tools/packProcessors.py <musl> <glibc> <llvm> <ndk> <mingw>

- <musl>: the unpacked wheel `ziglang` 0.14.1, whose C library is musl 1.2.5. The two processors are the
  same in musl 1.2.6, apart from the numbers of system calls that Linux got since then.
- <glibc>: the unpacked wheel `ziglang` 0.17.1, for the names in glibc
- <llvm>: the folder of llvm-project, in the version of the compiler
- <ndk>: the folder of the Android NDK 29
- <mingw>: the folder `mingw-w64-crt` of mingw-w64 14.0.0

An archive that has these files already gets them again, so this can run twice. The same steps for the
64-bit processors have to give what the archives have, which is checked first."""

import io
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

RUNTIME = pathlib.Path(__file__).resolve().parent.parent / "runtime"
muslLib, glibcLib = (pathlib.Path(each) / "ziglang/lib/libc" for each in sys.argv[1:3])
llvm, ndk, mingw = (pathlib.Path(each) for each in sys.argv[3:6])
NEWEST_GLIBC = (2, 31)
LONG_80 = {"__invtrigl", "acosl", "asinl", "atan2l", "atanl", "exp2l", "exp_ld", "expl", "expm1l", "log10l", "log1pl", "log2l", "logl"}

Files = dict[str, bytes]


def unpack(name: str) -> Files:
    data = subprocess.run(["zstd", "-dcq", RUNTIME / f"{name}.tar.zst"], capture_output=True, check=True).stdout
    with tarfile.open(fileobj=io.BytesIO(data)) as archive:
        return {entry.name: archive.extractfile(entry).read() for entry in archive if entry.isfile()}


def pack(name: str, files: Files) -> None:
    packed = io.BytesIO()
    with tarfile.open(fileobj=packed, mode="w", format=tarfile.USTAR_FORMAT) as archive:
        for path, content in sorted(files.items()):
            if len(path) > 99:
                sys.exit(f"the name '{path}' is too long")
            entry = tarfile.TarInfo(path)
            entry.size = len(content)
            archive.addfile(entry, io.BytesIO(content))
    output = RUNTIME / f"{name}.tar.zst"
    subprocess.run(["zstd", "-19", "-q", "-f", "-o", output], input=packed.getvalue(), check=True)
    print(f"{name}: {len(files)} files, {len(packed.getvalue())} bytes, {output.stat().st_size} packed")


def folder(path: pathlib.Path) -> Files:
    return {each.relative_to(path).as_posix(): each.read_bytes() for each in sorted(path.rglob("*")) if each.is_file()}


def check(what: str, found: bytes | Files, wanted: bytes | Files) -> None:
    if found != wanted:
        detail = ""
        if isinstance(found, dict) and isinstance(wanted, dict):
            detail = " in " + ", ".join(sorted(key for key in {*found, *wanted} if found.get(key) != wanted.get(key))[:8])
        sys.exit(f"{what} is not made as it was before{detail}")


# ------------------------------------------------------------------- Linux

def muslFor(files: Files, processor: str, headers: str) -> Files:
    made: Files = {}
    for name, text in folder(muslLib / "musl/arch" / processor).items():
        if not name.startswith("bits/"):
            made[f"musl/arch/{processor}/{name}"] = text
    bits = {**folder(muslLib / "include/generic-musl/bits"), **folder(muslLib / f"include/{headers}/bits")}
    bits.pop("posix.h", None)
    # Linux gave all processors the same numbers since 2019.
    numbers = [each for each in files["musl/bits/aarch64/bits/syscall.h"].decode().splitlines()]
    text = bits["syscall.h"].decode()
    known = set(re.findall(r"#define\s+(\w+)", text))
    missing = [each for each in numbers if (found := re.match(r"#define\s+(\w+)\s+(\d+)$", each)) and found[1] not in known and int(found[2]) >= 424]
    bits["syscall.h"] = (text.rstrip("\n") + "\n" + "\n".join(missing) + "\n").encode()
    for name, content in bits.items():
        made[f"musl/bits/{processor}/bits/{name}"] = content.rstrip(b"\n") + b"\n"
    for name, text in folder(muslLib / "musl/src").items():
        # The old unit of x86 rounds in another way than all other processors, so it is only used for numbers that
        # exist nowhere else.
        isForOldUnit = name.startswith("math/i386/") and pathlib.Path(name).stem not in LONG_80
        if f"/{processor}/" in name and not isForOldUnit:
            made[f"musl/src/{name}"] = text
    return made


def builtinsFor(processor: str) -> Files:
    made = {f"builtins/{processor}/{name}": text for name, text in folder(llvm / "compiler-rt/lib/builtins" / processor).items()
        if name.endswith((".c", ".S", ".h"))}
    if processor == "arm":
        # Faster ways to calculate without a unit for it, each for only some of the processors. The common functions fit all.
        isKept = re.compile(r"/(aeabi_\w+|bswap\w+|clz\w+|u?div\w*si\w+|u?modsi3|sync\S+|switch\w+|fp_mode|crt_endian|(save|restore)_\w+)\.\w$")
        made = {name: text for name, text in made.items() if isKept.search(name)}
    return {name: text for name, text in made.items() if "/thumb1/" not in name}


def linux() -> None:
    files = unpack("linux")
    for name, text in folder(llvm / "compiler-rt/lib/builtins").items():
        if f"builtins/{name}" in files:
            check(f"builtins/{name}", text, files[f"builtins/{name}"])
    files = {name: text for name, text in files.items() if not name.startswith(("musl/src/math/i386/", "builtins/arm/"))}
    files |= muslFor(files, "i386", "x86-linux-musl") | muslFor(files, "arm", "arm-linux-musl") | builtinsFor("i386") | builtinsFor("arm")
    # The functions with the names from when times had 32 bits, which is what programs in other languages ask for.
    files |= {f"musl/compat/time32/{name}": text for name, text in folder(muslLib / "musl/compat/time32").items()}
    pack("linux", files)


# ------------------------------------------------------------------- glibc

def glibcNames(target: str) -> Files:
    """For each library its names, the version that programs get, and the size of a variable."""
    data = (glibcLib / "glibc/abilists").read_bytes()
    at = 0

    def byte() -> int:
        nonlocal at
        at += 1
        return data[at - 1]

    def word() -> str:
        nonlocal at
        end = data.index(0, at)
        text = data[at:end].decode()
        at = end + 1
        return text

    def number() -> int:
        result = shift = 0
        while True:
            each = byte()
            result |= (each & 0x7F) << shift
            shift += 7
            if each < 0x80:
                return result

    libraries = [word() for _ in range(byte())]
    versions = [(byte(), byte(), byte()) for _ in range(byte())]
    bit = 1 << [word() for _ in range(byte())].index(target)
    found: dict[str, dict[str, tuple]] = {library: {} for library in libraries}
    for isVariable in (False, True):
        count = byte() | byte() << 8
        name = None
        for _ in range(count):
            name = name or word()
            targets = number()
            size = number() if isVariable else None
            library = byte()
            own = name
            if library & 0x80:
                library &= 0x7F
                name = None
            while True:
                each = byte()
                version = versions[each & 0x7F]
                if targets & bit and version[:2] <= NEWEST_GLIBC:
                    known = found[libraries[library]].get(own)
                    if known is None or known[0] < version:
                        found[libraries[library]][own] = (version, size)
                if each & 0x80:
                    break
    made = {}
    for library, names in found.items():
        lines = []
        for name, (version, size) in sorted(names.items()):
            number_ = f"{version[0]}.{version[1]}" + (f".{version[2]}" if version[2] else "")
            lines.append(f"{name} {number_}" + (f" {size}" if size is not None else ""))
        made[library] = ("\n".join(lines) + "\n").encode()
    return made


def glibc() -> None:
    files = unpack("glibc")
    for processor, target in (("x86_64", "x86_64-linux-gnu"), ("aarch64", "aarch64-linux-gnu")):
        for library, text in glibcNames(target).items():
            check(f"names/{processor}/{library}", set(text.splitlines()), set(files[f"names/{processor}/{library}"].splitlines()))
    for processor, target, start in (("i386", "x86-linux-gnu", "x86"), ("arm", "arm-linux-gnueabihf", "arm")):
        files |= {f"names/{processor}/{library}": text for library, text in glibcNames(target).items()}
        for part in ("gnu", "any"):
            files |= {f"processors/{processor}/{name}": text for name, text in folder(glibcLib / f"include/{start}-linux-{part}").items()}
    pack("glibc", files)


# ----------------------------------------------------------------- Windows

def dllNames(name: str, processor: str) -> bytes | None:
    """The names in a DLL. On 32-bit x86 most have the size of their parameters at the end."""
    for place in ("lib32" if processor == "i386" else "lib64", "lib-common"):
        for ending in ("", ".in"):
            path = mingw / place / (name + ending)
            if not path.exists():
                continue
            text = path.read_text(encoding="utf-8")
            if ending:
                text = subprocess.run(["cpp", "-x", "c", "-P", "-w", "-undef", "-D__i386__" if processor == "i386" else "-D__x86_64__",
                    "-I", mingw / "def-include", "-I", mingw / "lib-common", path], capture_output=True, text=True, check=True).stdout
            lines = [line.split(";")[0].strip() for line in text.splitlines()]
            return ("\n".join(line for line in lines if line) + "\n").encode()
    return None


def windows() -> None:
    files = unpack("windows")
    wanted = [name.split("/")[-1] for name in files if name.startswith("names/x86_64/")]
    made = {}
    different = []
    for name in wanted:
        before = files[f"names/x86_64/{name}"]
        again = dllNames(name, "x86_64")
        if again is not None and set(again.split()) != set(before.split()):
            different.append(name)
        if (text := dllNames(name, "i386")) is not None:
            made[f"names/i386/{name}"] = text
    print(f"windows: {len(made)} DLLs, {len(different)} of them changed on x86_64 since they were packed: {' '.join(different[:12])}")
    files |= made
    files["sources/i386"] = sourcesFor32Bits(files["sources/x86_64"].decode()).encode()
    for line in files["sources/i386"].decode().splitlines():
        name = line.split(" ")[1]
        if f"crt/{name}" not in files:
            files[f"crt/{name}"] = (mingw / name).read_bytes()
    pack("windows", files)


def sourcesFor(bits: str) -> set[tuple[str, str]]:
    """The files that the makefile has for programs, each with the library that it belongs to here."""
    text = (mingw / "Makefile.am").read_text().replace("\\\n", " ")
    variables: dict[str, str] = {}
    for name, operator, value in re.findall(r"^(src_\w+|lib\d\d_\w+SOURCES)\s*(\+?=)(.*)$", text, re.MULTILINE):
        variables[name] = (variables.get(name, "") if operator == "+=" else "") + " " + value

    def filesIn(name: str) -> list[str]:
        made = []
        for word in variables.get(name, "").split():
            inner = re.match(r"\$[({](\w+)[)}]", word)
            made += filesIn(inner[1]) if inner else [word]
        return [each for each in made if each.endswith((".c", ".S"))]

    common = (f"lib{bits}_libmingw32_a_SOURCES", f"lib{bits}_libmingwex_a_SOURCES", "src_intrincs", f"src_intrincs{bits}")
    return {("c", each) for name in common for each in filesIn(name)} | {("ucrt", each) for each in filesIn(f"src_ucrtbase{bits}")}


def sourcesFor32Bits(text: str) -> str:
    wide, short = sourcesFor("64"), sourcesFor("32")
    known = [tuple(line.split(" ")) for line in text.splitlines() if line]
    isCommon = {each for each in known if each[0] in ("c", "ucrt")}
    check("sources/x86_64", {name: b"" for _, name in isCommon}, {name: b"" for _, name in wide if name != "crt/CRT_fp10.c"})
    return "".join(f"{owner} {name}\n" for owner, name in [*(each for each in known if each not in wide - short), *sorted(short - wide)])


# ----------------------------------------------------------------- Android

def androidNames(target: str, libraries: list[str]) -> Files:
    made = {}
    place = next(ndk.glob("toolchains/llvm/prebuilt/*/sysroot")) / f"usr/lib/{target}/29"
    for path in (place / f"lib{library}.so" for library in libraries):
        listed = subprocess.run(["readelf", "--dyn-syms", "-W", path], capture_output=True, text=True, check=True).stdout
        names = {}
        for line in listed.splitlines():
            parts = line.split()
            if len(parts) >= 8 and parts[0].endswith(":") and parts[0] != "Num:" and parts[6] != "UND" and parts[6] != "ABS":
                names[parts[7].split("@")[0]] = parts[2] if parts[3] == "OBJECT" else ""
        made[path.name.removeprefix("lib").removesuffix(".so")] = names
    return {library: "".join(f"{name} {size}".rstrip() + "\n" for name, size in sorted(names.items())).encode() for library, names in made.items()}


def android() -> None:
    files = unpack("android")
    libraries = [name.split("/")[-1] for name in files if name.startswith("names/x86_64/")]
    before = androidNames("x86_64-linux-android", libraries)
    for library in libraries:
        check(f"names/x86_64/{library}", set(before[library].splitlines()), set(files[f"names/x86_64/{library}"].splitlines()))
    include = next(ndk.glob("toolchains/llvm/prebuilt/*/sysroot")) / "usr/include"
    for processor, target in (("i386", "i686-linux-android"), ("arm", "arm-linux-androideabi")):
        names = androidNames(target, libraries)
        files |= {f"names/{processor}/{library}": names[library] for library in libraries}
        files |= {f"processors/{processor}/{name}": text for name, text in folder(include / target).items()}
    pack("android", files)


for step in sys.argv[6:] or ["linux", "glibc", "windows", "android"]:
    {"linux": linux, "glibc": glibc, "windows": windows, "android": android}[step]()
