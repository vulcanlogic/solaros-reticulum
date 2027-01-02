#!/usr/bin/env python3
"""Build a native Reticulum shell or job entry with the SolarOS SDK."""

import argparse
from pathlib import Path
import subprocess
import sys


def build(args):
    root = args.firmware_project.resolve()
    runtime = root / "modules" / "espdl"
    sys.path[:0] = [str(root / "scripts"), str(runtime)]
    from verify import remove_noop_relocations, verify

    # The RISC-V port expects the firmware SDK to expose riscv_target_flags.
    # SDK checkouts that predate that port lack the helper; fall back to the
    # Xtensa flags until the SDK side lands.
    try:
        from build_native_component import riscv_target_flags
    except ImportError:
        def riscv_target_flags(target):
            return None

    arch = riscv_target_flags(args.target) or []
    riscv = bool(arch)
    compile_flags = arch if riscv else ["-mlongcalls", "-mtext-section-literals"]
    layout = ["-Wl,-z,max-page-size=4096,--no-relax"] if riscv else ["-Wl,-T," + str(runtime / "layout.ld")]
    args.output.mkdir(parents=True, exist_ok=True)
    prefix = str(args.cc).removesuffix("gcc")
    obj = args.output / f"{args.id}.o"
    elf = args.output / f"{args.id}.{args.type}.elf"
    includes = (Path(__file__).resolve().parent / "include", root / "include")
    subprocess.run([args.cc, "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror",
                    "-fPIC", "-ffreestanding", "-fvisibility=hidden", *compile_flags,
                    "-fno-unwind-tables", "-fno-asynchronous-unwind-tables",
                    *("-I" + str(path) for path in includes), "-c", args.source, "-o", obj], check=True)
    subprocess.run([args.cc, *arch, "-nostdlib", "-nostartfiles", "-shared", "-Wl,-Bsymbolic,--no-relax,-e,app_main",
                    *layout, obj, "-o", elf], check=True)
    strip_flags = ["--remove-section=.riscv.attributes"] if riscv else ["--remove-section=.got.loc",
                    "--remove-section=.dynamic", "--remove-section=.xt.lit",
                    "--remove-section=.xt.prop", "--remove-section=.xtensa.info"]
    subprocess.run([prefix + "strip", "--strip-unneeded", *strip_flags, elf], check=True)
    remove_noop_relocations(elf)
    entry = "solar_os_native_job_host_v1" if args.type == "job" else "solar_os_native_host_v1"
    machine = 243 if riscv else 94
    try:
        verify(elf, {entry, "memcpy", "memmove", "memset", "memcmp", "strlen"}, machine=machine)
    except TypeError:
        # SDK verify helpers that predate the RISC-V port take no machine.
        verify(elf, {entry, "memcpy", "memmove", "memset", "memcmp", "strlen"})
    print(f"{elf} ({elf.stat().st_size} bytes)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firmware-project", type=Path, required=True)
    parser.add_argument("--cc", required=True)
    parser.add_argument("--target", choices=("esp32s3", "esp32p4", "esp32s31"), default="esp32s3")
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--id", required=True)
    parser.add_argument("--type", choices=("app", "job"), required=True)
    parser.add_argument("--output", type=Path, required=True)
    build(parser.parse_args())
