#!/usr/bin/env python3
"""Build the installable Reticulum and LXMF library for ESP32-S3."""

import argparse
import concurrent.futures
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys


HERE = Path(__file__).resolve().parent
ENGINE = HERE / "engine"
VENDOR = HERE / "vendor" / "microreticulum"
RRCP_VENDOR = HERE / "vendor" / "rrcp" / "cpp" / "src"
DACAR_VENDOR = HERE / "vendor" / "dacar" / "cpp" / "src"

# Dacar translation units the RRCP engine needs. PosixStore is the loose-file
# backend (native only); RfedCompact and RnsChallenge bind Dacar's own RNS
# transport, which the SolarOS module does not ship.
DACAR_EXCLUDED = {"PosixStore.cpp", "RfedCompact.cpp", "RnsChallenge.cpp"}


def build(root, sdk, output):
    from fix_frames import fix
    from verify import remove_noop_relocations, verify

    from build_sdk import check_private_cxx_runtime, service_commands

    runtime = root / "modules" / "espdl"
    src_commands, cc, cpp = service_commands(sdk)
    compiler = shlex.split(cpp["command"])[0]
    if "xtensa-esp32s3-elf-g++" not in compiler:
        raise ValueError("Reticulum requires an ESP32-S3 SDK")
    check_private_cxx_runtime(compiler)
    prefix = compiler[:-3]
    output.mkdir(parents=True, exist_ok=True)

    def run(tool, *args):
        subprocess.run([prefix + tool, *map(str, args)], check=True)

    def compile_source(item):
        index, source = item
        entry = src_commands.get(source.name, cpp if source.suffix == ".cpp" else cc)
        args = shlex.split(entry["command"])
        include_dirs = [HERE / "include"]
        include_dirs.extend(root / path for path in ("src/services", "src/vendor", "src", "include", "modules"))
        args[1:1] = ["-I" + str(path) for path in include_dirs]
        args[-1] = str(source)
        obj = output / f"{index}-{source.stem}.o"
        args[args.index("-o") + 1] = str(obj)
        args.extend(["-fPIC", "-fvisibility=hidden", "-DSOLAR_OS_RETICULUM_EXTERNAL=1",
                     "-DSOLAR_OS_RETICULUM_NATIVE_CRYPTO=1",
                     "-DUSTORE_USE_UNIVERSALFS=1", "-DUSTORE_MAX_VALUE_LEN=16384",
                     "-DRNS_USE_FS=1", "-DRNS_LOG_LEVEL=4",
                     "-DRNS_PERSIST_PATHS=0", "-DRNS_PERSIST_KNOWN_DESTINATIONS=0",
                     "-DRNS_STAMP_BUDGET=200", "-DRNS_STAMP_TIMEOUT=240",
                     "-DRNS_PERSIST_HASHLIST=0", "-DRNS_RESOURCE_MAX_TRANSFER_SIZE=131072",
                     "-I" + str(HERE), "-I" + str(ENGINE),
                     "-I" + str(VENDOR),
                     "-I" + str(RRCP_VENDOR), "-I" + str(DACAR_VENDOR),
                     "-I" + str(HERE / "vendor/crypto")])
        if source.suffix == ".cpp" and (RRCP_VENDOR in source.parents or
                DACAR_VENDOR in source.parents):
            # GCC 15 dropped transitive <cstdint>; the vendored ports carry
            # the same workaround upstream.
            args.extend(["-include", "cstdint"])
        try:
            subprocess.run(args, cwd=entry["directory"], check=True,
                           stderr=subprocess.PIPE, text=True)
        except subprocess.CalledProcessError as failure:
            for line in (failure.stderr or "").splitlines():
                if "error:" in line:
                    print(line, flush=True)
            raise
        return obj

    sources = [HERE / "library.cpp", HERE / "port.c", ENGINE / "solar_os_dns.cpp", ENGINE / "reticulum_command.cpp",
               ENGINE / "reticulum_files.cpp",
               ENGINE / "solar_os_rrcp.cpp", ENGINE / "solar_os_rrcp_fs.cpp"]
    sources.extend(sorted((VENDOR / "microReticulum").rglob("*.cpp")))
    # The attermann Crypto classes vendored beside microReticulum: the
    # software SHA-256 that the stamp mining loop drives through the
    # SHA256Prefix midstate (see the Hashes.cpp overlay).
    sources.append(VENDOR / "SHA256.cpp")
    sources.append(VENDOR / "Hash.cpp")
    sources.append(VENDOR / "Crypto.cpp")
    # The local shared-instance interface needs POSIX sockets, which the
    # module does not carry: the device runs its own RNS stack and has no
    # shared instance to attach to.
    sources = [path for path in sources if "LocalInterface" not in path.name]
    sources.extend(sorted((VENDOR / "microReticulum").rglob("*.c")))
    sources.extend(path for path in sorted(RRCP_VENDOR.rglob("*.cpp"))
                   if path.name != "main.cpp"
                   and path.name != "PosixFs.cpp")
    sources.extend(path for path in sorted((DACAR_VENDOR / "Dacar").glob("*.cpp"))
                   if path.name not in DACAR_EXCLUDED)
    sources.extend(HERE / "vendor/crypto/ed25519" / name for name in (
        "fe.c", "ge.c", "keypair.c", "sc.c",
        "sha512.c", "sign.c", "verify.c"))
    sources.append(HERE / "vendor/crypto/x25519/x25519.c")
    sources.extend(ENGINE / f"solar_os_{name}" for name in (
        "reticulum.cpp", "reticulum_hdlc.c", "reticulum_lora.cpp", "reticulum_lora_frame.c",
        "reticulum_random.c", "reticulum_tcp.cpp", "lxmf.cpp", "lxmf_format.c",
        "lxmf_settings.c", "lxmf_stamp.c"))
    with concurrent.futures.ThreadPoolExecutor(max_workers=min(os.cpu_count() or 1, 12)) as pool:
        objects = list(pool.map(compile_source, enumerate(sources)))
    for name in ("anchor", "weak"):
        obj = output / f"{name}.o"
        run("gcc", "-c", runtime / f"{name}.S", "-o", obj)
        objects.append(obj)
    archives = []
    for name in ("libstdc++.a", "libm.a", "libgcc.a"):
        archive = subprocess.check_output([compiler, "-print-file-name=" + name], text=True).strip()
        private = output / name
        run("objcopy", "--set-section-flags", ".rodata*=alloc,load,data,contents",
            "--set-section-flags", ".gcc_except_table*=alloc,load,data,contents",
            "--set-section-flags", ".eh_frame*=alloc,load,data,contents", archive, private)
        archives.append(private)
    combined = output / "bundle.o"
    local = output / "local.o"
    debug = output / "reticulum.debug.elf"
    run("g++", "-r", "-nostdlib", *objects, "-Wl,--start-group", *archives,
        "-Wl,--end-group", "-o", combined)
    run("objcopy", "--keep-global-symbol=app_main", combined, local)
    run("g++", "-nostartfiles", "-nostdlib", "-shared", "-Wl,-Bsymbolic",
        "-Wl,-T," + str(runtime / "layout.ld"), "-Wl,-e,app_main", local, "-o", debug)
    artifact = output / "messaging-reticulum.library.elf"
    shutil.copyfile(debug, artifact)
    remove_noop_relocations(artifact)
    fix(artifact)
    # The firmware's module import surface: the four SolarOS native host
    # tables, the calls the native substrate exports (port.c resolves
    # everything else in-module), and the ELF loader's libc table
    # (strtol, strftime, strerror, __getreent). Anything beyond this set
    # fails ELF symbol resolution on the device, so the verify is the
    # contract — extend it only together with the firmware.
    allowed = {"solar_os_native_library_host_v1", "memcpy", "memmove", "memset",
               "memcmp", "strlen", "strtol", "strftime", "strerror", "__getreent"}
    verify(artifact, allowed)
    run("strip", "--strip-unneeded", "--remove-section=.got.loc", "--remove-section=.dynamic",
        "--remove-section=.xt.lit", "--remove-section=.xt.prop", "--remove-section=.xtensa.info", artifact)
    verify(artifact, allowed)
    print(f"{artifact} ({artifact.stat().st_size} bytes)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--environment", default="thinknode_m9")
    parser.add_argument("--firmware-project", type=Path, default=HERE.parent / "solar_os",
                        help="matching SolarOS checkout (default: ../solar_os)")
    parser.add_argument("--sdk-build-dir", type=Path, help="reuse a matching SDK compile database")
    parser.add_argument("--output", type=Path, default=HERE / "build")
    options = parser.parse_args()
    root = options.firmware_project.resolve()
    if not (root / "scripts" / "build_sdk.py").is_file() or not (root / "modules" / "espdl" / "verify.py").is_file():
        parser.error(f"--firmware-project does not contain the SolarOS native build tools: {root}")
    sys.path[:0] = [str(root / "scripts"), str(root / "modules" / "espdl")]
    from build_sdk import prepare

    sdk = options.sdk_build_dir.resolve() if options.sdk_build_dir else prepare(root, options.environment, "reticulum")
    build(root, sdk, options.output.resolve())
