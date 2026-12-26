#!/usr/bin/env python3
"""Packs the C++ library of LLVM into `runtime/cpp.tar.zst`, for `source/c/SystemLibrary.cpp`:

    python3 tools/packCpp.py <folder of llvm-project> <clang++>

The folder needs the version of LLVM that the compiler has. The archive has the headers for programs in
`include`, and the sources of libc++, libc++abi and libunwind. Clang finds out which headers of LLVM's
own C library the sources need."""

import io
import pathlib
import subprocess
import sys
import tarfile

root = pathlib.Path(sys.argv[1]).resolve()
clang = sys.argv[2]
output = pathlib.Path(__file__).resolve().parent.parent / "runtime" / "cpp.tar.zst"

SETTINGS = """// The settings of libc++ for all systems that Tempra builds for.
#ifndef _LIBCPP___CONFIG_SITE
#define _LIBCPP___CONFIG_SITE

#define _LIBCPP_ABI_VERSION 1
#define _LIBCPP_ABI_NAMESPACE __1
#define _LIBCPP_ABI_FORCE_ITANIUM 0
#define _LIBCPP_ABI_FORCE_MICROSOFT 0
#define _LIBCPP_HAS_THREADS 1
#define _LIBCPP_HAS_MONOTONIC_CLOCK 1
#if defined(__wasm__) || (defined(__linux__) && !defined(__ANDROID__) && !defined(__GLIBC_MINOR__))
#define _LIBCPP_HAS_MUSL_LIBC 1
#else
#define _LIBCPP_HAS_MUSL_LIBC 0
#endif
#ifdef _WIN32
#define _LIBCPP_HAS_THREAD_API_PTHREAD 0
#define _LIBCPP_HAS_THREAD_API_WIN32 1
#else
#define _LIBCPP_HAS_THREAD_API_PTHREAD 1
#define _LIBCPP_HAS_THREAD_API_WIN32 0
#endif
#define _LIBCPP_HAS_THREAD_API_EXTERNAL 0
#define _LIBCPP_HAS_THREAD_API_C11 0
#define _LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS
#define _LIBCPP_HAS_VENDOR_AVAILABILITY_ANNOTATIONS 0
#define _LIBCPP_HAS_FILESYSTEM 1
#define _LIBCPP_HAS_RANDOM_DEVICE 1
#define _LIBCPP_HAS_LOCALIZATION 1
#define _LIBCPP_HAS_UNICODE 1
#define _LIBCPP_HAS_WIDE_CHARACTERS 1
#define _LIBCPP_HAS_TIME_ZONE_DATABASE 0
#define _LIBCPP_INSTRUMENTED_WITH_ASAN 0
#define _LIBCPP_PSTL_BACKEND_STD_THREAD
#define _LIBCPP_HARDENING_MODE_DEFAULT _LIBCPP_HARDENING_MODE_NONE
#define _LIBCPP_ASSERTION_SEMANTIC_DEFAULT _LIBCPP_ASSERTION_SEMANTIC_HARDENING_DEPENDENT
#define _LIBCPP_LIBC_PICOLIBC 0
#define _LIBCPP_LIBC_NEWLIB 0
#define _LIBCPP_LIBC_LLVM_LIBC 0

#endif
"""

files = {"include/__config_site": SETTINGS.encode()}


def add(folder: str, target: str, wanted=lambda path: True) -> None:
    for path in sorted((root / folder).rglob("*")):
        name = path.relative_to(root / folder).as_posix()
        if path.is_file() and path.name not in ("CMakeLists.txt", ".clang-format") and wanted(name):
            files[f"{target}/{name}"] = path.read_bytes()


# `__cxx03` is the library for C++ from before 2011.
add("libcxx/include", "include", lambda name: not name.startswith(("__cxx03", "module.modulemap")) and not name.endswith(".in"))
files["include/__assertion_handler"] = (root / "libcxx/vendor/llvm/default_assertion_handler.in").read_bytes()
add("libcxxabi/include", "include", lambda name: name.endswith(".h"))
add("libcxx/src", "libcxx/src", lambda name: not name.startswith(("support/ibm", "experimental", "pstl")))
add("libcxxabi/src", "libcxxabi/src", lambda name: "." in name and "apple" not in name and not name.startswith(("demangle/README", "demangle/cp-to")))
add("libunwind/src", "libunwind/src", lambda name: "AIX" not in name)
add("libunwind/include", "libunwind/include", lambda name: name.endswith(".h"))
files["LICENSE.TXT"] = (root / "libcxxabi/LICENSE.TXT").read_bytes()

# The headers of the C library of LLVM, for numbers in texts.
for triple in ("x86_64-linux-gnu", "aarch64-linux-gnu", "x86_64-windows-gnu", "wasm32-unknown-unknown"):
    listed = subprocess.run([clang, f"--target={triple}", "-std=c++23", "-M", "-MG", f"-I{root}/libc", f"-I{root}/libcxx/src",
        "-DLIBC_NAMESPACE=x", "-D_LIBCPP_BUILDING_LIBRARY", str(root / "libcxx/src/charconv.cpp")], capture_output=True, text=True).stdout
    for word in listed.replace("\\\n", " ").split():
        path = pathlib.Path(word)
        if path.is_absolute() and path.resolve().is_relative_to(root / "libc"):
            files[f"libc/{path.resolve().relative_to(root / 'libc').as_posix()}"] = path.read_bytes()

# The web has musl, and so the same functions for the languages of the world as Linux.
locale = "include/__locale_dir/locale_base_api.h"
before = b"#  elif defined(__linux__)\n"
if files[locale].count(before) != 1:
    sys.exit(f"'{locale}' is not as it was")
files[locale] = files[locale].replace(before, b"#  elif defined(__linux__) || defined(__EMSCRIPTEN__)\n")
# musl comes without the headers of Linux itself, and this is all that the sources need of them.
files["musl/linux/futex.h"] = b"#pragma once\n#define FUTEX_WAIT_PRIVATE 128\n#define FUTEX_WAKE_PRIVATE 129\n"
files["musl/sys/random.h"] = b"#pragma once\n#include_next <sys/random.h>\n#include <unistd.h> // It has `getentropy`.\n"

packed = io.BytesIO()
with tarfile.open(fileobj=packed, mode="w", format=tarfile.USTAR_FORMAT) as archive:
    for name, content in sorted(files.items()):
        if len(name) > 99:
            sys.exit(f"the name '{name}' is too long")
        entry = tarfile.TarInfo(name)
        entry.size = len(content)
        archive.addfile(entry, io.BytesIO(content))
subprocess.run(["zstd", "-19", "-q", "-f", "-o", output], input=packed.getvalue(), check=True)
print(f"{len(files)} files, {len(packed.getvalue())} bytes, {output.stat().st_size} packed")
