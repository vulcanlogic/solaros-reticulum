#!/usr/bin/env python3
"""Build a native Reticulum shell or job entry with the SolarOS SDK."""

import argparse
from pathlib import Path
import subprocess
import sys


def build(args):
    root = args.firmware_project.resolve()
    runtime = root / "modules" / "espdl"
    sys.path.insert(0, str(runtime))
    from verify import remove_noop_relocations, verify

    args.output.mkdir(parents=True, exist_ok=True)
    prefix = str(args.cc).removesuffix("gcc")
    obj = args.output / f"{args.id}.o"
    elf = args.output / f"{args.id}.{args.type}.elf"
    includes = (Path(__file__).resolve().parent / "include", root / "include")
    subprocess.run([args.cc, "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror",
                    "-fPIC", "-ffreestanding", "-fvisibility=hidden", "-mlongcalls", "-mtext-section-literals",
                    "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
                    *("-I" + str(path) for path in includes), "-c", args.source, "-o", obj], check=True)
    subprocess.run([args.cc, "-nostdlib", "-nostartfiles", "-shared", "-Wl,-Bsymbolic,--no-relax,-e,app_main",
                    "-Wl,-T," + str(runtime / "layout.ld"), obj, "-o", elf], check=True)
    subprocess.run([prefix + "strip", "--strip-unneeded", "--remove-section=.got.loc",
                    "--remove-section=.dynamic", "--remove-section=.xt.lit",
                    "--remove-section=.xt.prop", "--remove-section=.xtensa.info", elf], check=True)
    remove_noop_relocations(elf)
    entry = "solar_os_native_job_host_v1" if args.type == "job" else "solar_os_native_host_v1"
    verify(elf, {entry, "memcpy", "memmove", "memset", "memcmp", "strlen"})
    print(f"{elf} ({elf.stat().st_size} bytes)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firmware-project", type=Path, required=True)
    parser.add_argument("--cc", required=True)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--id", required=True)
    parser.add_argument("--type", choices=("app", "job"), required=True)
    parser.add_argument("--output", type=Path, required=True)
    build(parser.parse_args())
