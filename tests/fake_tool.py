import json
import os
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

STATE = Path(os.environ["FAKE_STATE"])
NAME = Path(sys.argv[0]).name
ARGS = sys.argv[1:]
WATCHED = ("DISPLAY", "XAUTHORITY", "KYTY_RT_STATS", "__GL_SHADER_DISK_CACHE", "__GL_SHADER_DISK_CACHE_PATH",
           "__GL_SHADER_DISK_CACHE_APP_NAME", "KYTY_NATIVE_RT", "KYTY_PIPELINE_COMPILE_AUDIT")


def record():
    entry = {"name": NAME, "argv": ARGS, "cwd": os.getcwd(), "pid": os.getpid(),
             "env": {key: os.environ[key] for key in WATCHED if key in os.environ}}
    with (STATE / "calls.jsonl").open("a") as calls:
        calls.write(json.dumps(entry) + "\n")


def flag(name):
    return (STATE / name).exists()


def take(name):
    path = STATE / name
    if not path.exists():
        return False
    left = int(path.read_text() or "0")
    if left <= 0:
        return False
    path.write_text(str(left - 1))
    return True


def option(args, name):
    return args[args.index(name) + 1] if name in args else None


def build_precache():
    build, out = Path(ARGS[0]), Path(ARGS[1])
    out.mkdir(parents=True, exist_ok=True)
    tool = out / "kyty_precache"
    tool.write_text(f"#!{sys.executable}\n" + Path(__file__).read_text())
    tool.chmod(0o755)
    header = build / "core/kyty/generated/kytyShaderStoreStamp.h"
    (out / "kytyShaderStoreStamp.h").write_bytes(header.read_bytes())
    print("built", tool)
    return 0


def cache_store():
    args = list(ARGS)
    root = Path(option(args, "--root") or ".")
    stem = option(args, "--stem")
    for name in ("--root", "--stem"):
        if name in args:
            index = args.index(name)
            del args[index:index + 2]
    command, rest = args[0], args[1:]
    shared = root / "shared"
    if command == "stamp":
        text = (Path(rest[0]) / "core/kyty/generated/kytyShaderStoreStamp.h").read_text()
        print(f"0x{int(text.split()[-1], 16):016x}")
    elif command == "init":
        shared.mkdir(parents=True, exist_ok=True)
        (shared / f"{stem}.code").touch()
        with (shared / f"{stem}.shared.kpm").open("a") as kpm:
            kpm.write(" ".join(rest) + "\n")
        print(f"[cache] shared: merged {' '.join(rest)}")
    elif command == "status":
        refused = (shared / "refused.txt").read_text().count("\n") if (shared / "refused.txt").exists() else 0
        print(f"shared: 3 shaders, 2 modules, 1 pipelines, 0 tessellation layouts, refused {refused}")
    elif command == "prepare":
        Path(rest[0]).mkdir(parents=True, exist_ok=True)
        print(f"[cache] {rest[0]}: stamp {option(rest, '--stamp')}, nothing precooked for this stamp")
    elif command == "driver-cache-env":
        print("unset DISPLAY XAUTHORITY")
        print("export __GL_SHADER_DISK_CACHE=1")
        print(f"export __GL_SHADER_DISK_CACHE_PATH='{root / 'nvcache'}'")
        print(f"export __GL_SHADER_DISK_CACHE_APP_NAME={option(rest, '--app-name')}")
    elif command == "signature":
        if not flag("signature"):
            print(f"no driver cache with a device signature in {rest[0]}", file=sys.stderr)
            return 1
        print((STATE / "signature").read_text().strip())
    elif command == "refuse":
        shared.mkdir(parents=True, exist_ok=True)
        with (shared / "refused.txt").open("a") as refused:
            refused.write(f"{rest[0]}  # {' '.join(rest[1:])}\n")
    elif command == "drop":
        print(f"[drop] {rest[0]}: 1 modules, 0 pipelines removed")
    elif command == "import-stamp":
        (root / "by-stamp" / option(rest, "--stamp")).mkdir(parents=True, exist_ok=True)
        print("[cache] imported")
    elif command == "index-binaries":
        print("[cache] 0 binary keys referenced")
    elif command == "merge":
        print("[cache] merged" + (" with recovery" if "--recover" in rest else ""))
    else:
        print(f"unknown command {command}", file=sys.stderr)
        return 2
    return 0


def precache():
    args = list(ARGS)
    binary = Path(option(args, "--binary"))
    del args[args.index("--binary"):args.index("--binary") + 2]
    command, rest = args[0], args[1:]
    if command == "inventory":
        output = Path(rest[1])
        if output.exists():
            print(f"precache: {output} exists", file=sys.stderr)
            return 1
        output.mkdir()
        if flag("inventory-hang"):
            time.sleep(60)
        (output / "shaders.code").write_bytes(b"KTYCODE1")
        (output / "compute-recipes.txt").write_text("kyty compute recipes 2\n")
        if "--graphics-bundle" in rest:
            (output / "graphics-code.kpm").write_text("# kyty pipeline manifest v1\n")
            (output / "graphics-effects.kpm").write_text("# kyty pipeline manifest v1\n")
        return 0
    if command == "prepare":
        root = Path(tempfile.mkdtemp(prefix="compute-", dir=binary.parent))
        print(root, flush=True)
        (root / "_PipelineCache").mkdir()
        (root / "_PipelineCache/shaders.compute.kpm").write_text("# kyty pipeline manifest v1\n")
        print("2 modules, recipe status {0: 2}")
        return 0
    if command == "prepare-graphics":
        output = Path(rest[1])
        if output.exists() or output.parent != binary.parent:
            return 1
        (output / "_PipelineCache").mkdir(parents=True)
        (output / "_PipelineCache/shaders.graphics.kpm").write_text("# kyty pipeline manifest v1\n")
        return 0
    return 2


def gdb():
    command = ARGS[ARGS.index("--args") + 1:]
    child = subprocess.Popen(command)
    code = child.wait()
    if code == -signal.SIGSEGV:
        shader = (STATE / "crash-hash").read_text().strip() if flag("crash-hash") else "00000000000000ab"
        print(f"[precook-crash] signal=SIGSEGV kind=compute hash={shader} thread=worker frame=CreateComputePipeline", flush=True)
        return 139
    return 128 - code if code < 0 else code


def systemd_run():
    command = ARGS[ARGS.index("--") + 1:]
    os.execvp(command[0], command)


def kyty_precache():
    if take("crash-count"):
        print("kyty_precache: 5 s, modules en file 3 (dont calculs 1), pipelines en file 1", flush=True)
        os.kill(os.getpid(), signal.SIGSEGV)
    if flag("timeout"):
        print("kyty_precache: time limit", flush=True)
        return 124
    if flag("slow"):
        def stop(*_):
            (STATE / "stopped").write_text(str(os.getpid()))
            print("kyty_precache: stop requested", flush=True)
            sys.exit(143)
        signal.signal(signal.SIGTERM, stop)
        (STATE / "cooking").write_text(str(os.getpid()))
        for second in range(600):
            sample = {"seconds": second, "compute": [second, 120], "graphics": [0, 0], "pipelines": [second * 2, 240],
                      "queued": 3, "running": 1, "workers": 4, "scanning": 0}
            print("precook-progress " + json.dumps(sample), flush=True)
            print(f"kyty_precache: {second} s, modules en file 3 (dont calculs 1), pipelines en file 1", flush=True)
            time.sleep(0.1)
        return 124
    print("Pipeline manifest: idle at 1.0 s", flush=True)
    print("kyty_precache: done", file=sys.stderr, flush=True)
    return 0


def audit():
    text = Path(ARGS[0]).read_text(errors="replace")
    compiles = text.count("event=compile_required")
    translations = text.count("[kyty-variant] build")
    work = "first_draw" in text
    report = {"guest_work_observed": work, "guest_shader_builds": translations,
              "guest_creates_requiring_compilation": compiles,
              "zero_compilation_observed": work and not compiles and not translations}
    print(json.dumps(report, indent=2))
    return 0 if report["zero_compilation_observed"] else 1


def main():
    record()
    handlers = {"build-precache": build_precache, "cache_store.py": cache_store, "precache": precache, "gdb": gdb,
                "systemd-run": systemd_run, "kyty_precache": kyty_precache, "kyty_precook_audit.py": audit}
    return handlers[NAME]()


if __name__ == "__main__":
    sys.exit(main())
