#!/usr/bin/env python3

import os
import re
import shutil
import subprocess
import sys
import tempfile
import platform
import datetime
from pathlib import Path


def print_help(prog):
    print(
        "\n".join(
            [
                f"Usage: {prog} [options] <target>",
                f"       {prog} tutorial",
                "",
                "Options:",
                "  --conf-release, -ConfRelease, -cr  Select Release mainconfig",
                "  --conf-debug, -ConfDebug, -cd      Select Debug mainconfig",
                "  --mainconf X, -mc X                Select mainconfig by index or name",
                "  --list-conf P, -lc P               List mainconfigs for a package",
                "  --release, -Release, -r            Use release build flags in umk",
                "  --method X, -m X                   Select build method by index, name, or path",
                "  --list-methods, -ListMethods       List build methods and exit",
                "  --clean, -Clean, -c                Clean build",
                "  --jobs N, -j N, -jN                Parallel jobs",
                "  --verbose, -Verbose, -v            Verbose output",
                "  --dump-cmd                         Dump the umk command and exit",
                "  --help, -Help                      Show this help",
            ]
        )
    )


def print_tutorial(prog):
    print(
        "\n".join(
            [
                "Build tutorial",
                "",
                "Common usage:",
                f"  {prog} --conf-release --release Overlook",
                f"  {prog} -cr -r Overlook",
                f"  {prog} --conf-debug --release Overlook",
                f"  {prog} -cd -r Overlook",
                "",
                "Select a mainconfig explicitly:",
                f"  {prog} --list-conf Overlook",
                f"  {prog} --mainconf 0 Overlook",
                f"  {prog} --mainconf \"GUI MT\" Overlook",
            ]
        )
    )


def parse_args(argv):
    opts = {
        "conf_mode": None,
        "release": False,
        "clean": False,
        "jobs": None,
        "verbose": False,
        "method": None,
        "list_methods": False,
        "list_conf": None,
        "mainconf": None,
        "target": None,
        "dump_cmd": False,
        "help": False,
    }
    i = 0
    while i < len(argv):
        arg = argv[i]
        lower = arg.lower()
        if lower in ("--help", "-help", "-h"):
            opts["help"] = True
            i += 1
            continue
        if lower in ("--conf-release", "-confrelease", "-cr"):
            opts["conf_mode"] = "release"
            i += 1
            continue
        if lower in ("--conf-debug", "-confdebug", "-cd"):
            opts["conf_mode"] = "debug"
            i += 1
            continue
        if lower in ("--list-conf", "-list-conf", "-lc"):
            if i + 1 >= len(argv):
                raise ValueError("Missing value for list-conf")
            i += 1
            opts["list_conf"] = argv[i]
            i += 1
            continue
        if lower in ("--mainconf", "-mainconf", "-mc"):
            if i + 1 >= len(argv):
                raise ValueError("Missing value for mainconf")
            i += 1
            opts["mainconf"] = argv[i]
            i += 1
            continue
        if lower.startswith("--mainconf="):
            opts["mainconf"] = arg.split("=", 1)[1]
            i += 1
            continue
        if lower.startswith("-mc") and len(arg) > 3:
            opts["mainconf"] = arg[3:]
            i += 1
            continue
        if lower in ("--release", "-release", "-r"):
            opts["release"] = True
            i += 1
            continue
        if lower in ("--list-methods", "-listmethods"):
            opts["list_methods"] = True
            i += 1
            continue
        if lower in ("--method", "-method", "-m"):
            if i + 1 >= len(argv):
                raise ValueError("Missing value for method")
            i += 1
            opts["method"] = argv[i]
            i += 1
            continue
        if lower.startswith("--method="):
            opts["method"] = arg.split("=", 1)[1]
            i += 1
            continue
        if lower.startswith("-m") and len(arg) > 2:
            opts["method"] = arg[2:]
            i += 1
            continue
        if lower in ("--clean", "-clean", "-c"):
            opts["clean"] = True
            i += 1
            continue
        if lower in ("--verbose", "-verbose", "-v"):
            opts["verbose"] = True
            i += 1
            continue
        if lower in ("--dump-cmd", "-dump-cmd"):
            opts["dump_cmd"] = True
            i += 1
            continue
        if lower in ("--jobs", "-jobs", "-j"):
            if i + 1 >= len(argv):
                raise ValueError("Missing value for jobs")
            i += 1
            opts["jobs"] = parse_jobs(argv[i])
            i += 1
            continue
        if lower.startswith("--jobs="):
            opts["jobs"] = parse_jobs(arg.split("=", 1)[1])
            i += 1
            continue
        if lower.startswith("-j") and len(arg) > 2:
            opts["jobs"] = parse_jobs(arg[2:])
            i += 1
            continue
        if arg.startswith("-"):
            raise ValueError(f"Unknown option: {arg}")
        if opts["target"] is not None:
            raise ValueError("Only one target is supported")
        opts["target"] = arg
        i += 1
    return opts


def parse_jobs(value):
    try:
        jobs = int(value, 10)
    except ValueError as exc:
        raise ValueError(f"Invalid jobs value: {value}") from exc
    if jobs <= 0:
        raise ValueError("Jobs must be positive")
    return jobs


def find_repo_root():
    return Path(__file__).resolve().parent.parent


def resolve_upp_path(repo_root, target):
    target_path = Path(target)
    if target_path.is_dir():
        candidates = list(target_path.glob("*.upp"))
        if len(candidates) == 1:
            return candidates[0].resolve()
        if len(candidates) > 1:
            raise ValueError(
                f"Multiple .upp files in {target_path}: "
                + ", ".join(str(path) for path in candidates)
            )
        raise ValueError(f"No .upp file found in {target_path}")
    if target_path.suffix == ".upp":
        path = target_path
        if not path.is_absolute():
            path = repo_root / path
        if not path.exists():
            raise ValueError(f"Missing .upp file: {path}")
        return path.resolve()
    return find_upp_by_name(repo_root, f"{target}.upp")


def find_upp_by_name(repo_root, filename):
    search_roots = [
        repo_root / "src",
        repo_root / "upptst",
    ]
    matches = []
    for root in search_roots:
        if not root.exists():
            continue
        matches.extend(root.rglob(filename))
    if not matches:
        raise ValueError(f"Unable to locate .upp file for {filename}")
    if len(matches) > 1:
        raise ValueError(
            f"Multiple .upp files named {filename}: "
            + ", ".join(str(path) for path in matches)
        )
    return matches[0].resolve()


def read_mainconfigs(upp_path):
    text = upp_path.read_text(encoding="utf-8", errors="replace")
    lines = text.splitlines()
    start = None
    for idx, line in enumerate(lines):
        if line.strip() == "mainconfig":
            start = idx + 1
            break
    if start is None:
        return []
    block_lines = []
    for line in lines[start:]:
        if not line.strip():
            if block_lines:
                break
            continue
        if line[:1].isspace():
            block_lines.append(line)
            continue
        break
    block = "\n".join(block_lines)
    entries = re.findall(r'"([^"]*)"\s*=\s*"([^"]*)"', block)
    return [{"name": name, "flags": flags} for name, flags in entries]


def config_matches_os(name, is_windows):
    lower = name.lower()
    has_windows = "windows" in lower
    has_posix = "posix" in lower
    if has_windows and not is_windows:
        return False
    if has_posix and is_windows:
        return False
    return True


def select_config(configs, conf_mode, is_windows):
    eligible = [cfg for cfg in configs if config_matches_os(cfg["name"], is_windows)]
    if not configs:
        return None, None
    if conf_mode is None:
        if eligible:
            return eligible[0], configs.index(eligible[0])
        return configs[0], 0
    mode = conf_mode.lower()
    for cfg in eligible:
        name_lower = cfg["name"].lower()
        if mode == "release" and "release" in name_lower:
            return cfg, configs.index(cfg)
        if mode == "debug" and "debug" in name_lower:
            return cfg, configs.index(cfg)
    return configs[0], 0


def normalize_flags(flags):
    return ",".join(split_flags(flags))


def split_flags(flags):
    tokens = [token for token in re.split(r"[\s,]+", flags.strip()) if token]
    normalized = []
    for token in tokens:
        token = token.strip(",;")
        if not token:
            continue
        normalized.append(token)
    return normalized


def apply_debug_full(flags, release):
    if not flags:
        return []
    normalized = split_flags(flags) if isinstance(flags, str) else list(flags)
    filtered = []
    for flag in normalized:
        check = flag.lstrip(".")
        if check in ("DEBUG_FULL", "FULL_DEBUG"):
            continue
        filtered.append(flag)
    if not release:
        filtered.append("DEBUG_FULL")
    return filtered


def select_config_by_token(configs, token):
    token = token.strip()
    try:
        index = int(token, 10)
    except ValueError:
        index = None
    if index is not None:
        if index < 0 or index >= len(configs):
            raise ValueError(f"Mainconfig index out of range: {index}")
        return configs[index], index
    for idx, cfg in enumerate(configs):
        if cfg["name"].lower() == token.lower():
            return cfg, idx
    raise ValueError(f"Unknown mainconfig: {token}")


def collect_methods_posix():
    methods = []
    seen = set()
    base = Path("~/.config/u++").expanduser()
    for method_dir in [base / "theide", base / "umk"]:
        if not method_dir.exists():
            continue
        for path in method_dir.glob("*.bm"):
            key = path.resolve()
            if key in seen:
                continue
            seen.add(key)
            methods.append(
                {
                    "name": path.stem,
                    "display": path.stem,
                    "path": path,
                }
            )
    return methods


def collect_methods_windows():
    home = Path.home()
    methods = []
    for path in (home / "upp").glob("*.bm"):
        methods.append(
            {
                "name": path.stem,
                "display": path.stem,
                "path": path,
            }
        )
    return methods


def resolve_method(methods, method_arg):
    if method_arg is None:
        return None
    try:
        index = int(method_arg, 10)
    except ValueError:
        index = None
    if index is not None:
        if index < 0 or index >= len(methods):
            raise ValueError(f"Build method index out of range: {index}")
        return methods[index]
    for method in methods:
        if method["name"].lower() == method_arg.lower():
            return method
    raise ValueError(f"Unknown build method: {method_arg}")


def default_build_model(methods):
    if not methods:
        return None
    for name in ("CLANG", "GCC"):
        for method in methods:
            if method["name"].upper() == name:
                return method
    return methods[0]


def list_methods(methods):
    if not methods:
        print("No build methods found.")
        return
    for idx, method in enumerate(methods):
        print(f"[{idx}] {method['name']}: {method['path']}")


def build_command(
    umk_path, roots, target, build_model, build_flags, flags, output_path, jobs, verbose
):
    args = [umk_path, roots, target, str(build_model), build_flags]
    if jobs:
        args.append(f"-H{jobs}")
    if flags:
        args.append(f"+{flags}")
    args.append(str(output_path))
    if verbose:
        print("Command:", " ".join(args))
    return args


def resolve_umk_path():
    path = shutil.which("umk")
    if path:
        return path
    raise FileNotFoundError("umk executable not found in PATH.")


def main():
    try:
        opts = parse_args(sys.argv[1:])
    except ValueError as exc:
        print(exc, file=sys.stderr)
        return 2
    if not sys.argv[1:] or opts["help"]:
        print_help(Path(sys.argv[0]).name)
        return 0
    if opts["list_methods"]:
        methods = collect_methods_windows() if os.name == "nt" else collect_methods_posix()
        list_methods(methods)
        return 0
    if opts["list_conf"]:
        repo_root = find_repo_root()
        try:
            upp_path = resolve_upp_path(repo_root, opts["list_conf"])
        except ValueError as exc:
            print(exc, file=sys.stderr)
            return 2
        configs = read_mainconfigs(upp_path)
        if not configs:
            print("No mainconfig entries found.")
            return 0
        for idx, cfg in enumerate(configs):
            print(f"[{idx}] {cfg['name']} = {cfg['flags']}")
        return 0

    if not opts["target"]:
        print("Missing target.", file=sys.stderr)
        return 2
    if opts["target"].lower() == "tutorial":
        print_tutorial(Path(sys.argv[0]).name)
        return 0

    repo_root = find_repo_root()
    try:
        upp_path = resolve_upp_path(repo_root, opts["target"])
    except ValueError as exc:
        print(exc, file=sys.stderr)
        return 2

    target = upp_path.stem
    is_windows = os.name == "nt"
    methods = collect_methods_windows() if is_windows else collect_methods_posix()
    configs = read_mainconfigs(upp_path)

    if opts["mainconf"]:
        selected, index = select_config_by_token(configs, opts["mainconf"])
    else:
        selected, index = select_config(configs, opts["conf_mode"], is_windows)

    flags = ""
    if selected:
        flags = normalize_flags(selected["flags"])

    if flags:
        flags = ",".join(apply_debug_full(flags, opts["release"]))
    elif not opts["release"]:
        flags = "DEBUG_FULL"

    build_method = resolve_method(methods, opts["method"]) or default_build_model(methods)
    if build_method is None:
        print("No suitable build method found.", file=sys.stderr)
        return 2
    build_model = build_method["path"]

    build_flags = "-bsH1" if opts["release"] else "-bsdH1"
    if opts["clean"]:
        build_flags += "a"

    # Define roots for Overlook
    # 1. src/ - Local packages
    # 2. ~/Dev/ConvNetCpp/src/ - ConvNet packages
    # 3. ~/upp/uppsrc/ - Standard U++ packages
    roots_list = [
        str(repo_root / "src"),
        str(repo_root / "upptst"),
        str(Path("~/Dev/ConvNetCpp/src").expanduser()),
        str(Path("~/Dev/ai-upp/uppsrc").expanduser()),
        str(Path("~/Dev/ai-upp/bazaar").expanduser()),
        str(Path("~/upp/uppsrc").expanduser()),
    ]
    roots = ",".join(roots_list)
    
    output_name = f"{target}.exe" if is_windows else target
    output_path = repo_root / "bin" / output_name
    output_path.parent.mkdir(parents=True, exist_ok=True)

    if opts["verbose"]:
        if selected:
            print(f"Mainconfig: [{index}] {selected['name']}")
        print(f"Flags: {flags if flags else '(none)'}")
        print(f"Build model: {build_model}")
        print(f"Roots: {roots}")

    try:
        umk_path = resolve_umk_path()
    except FileNotFoundError as exc:
        print(exc, file=sys.stderr)
        return 2
        
    args = build_command(
        umk_path,
        roots,
        target,
        build_model,
        build_flags,
        flags,
        output_path,
        opts["jobs"],
        opts["verbose"],
    )
    
    if opts["dump_cmd"]:
        print(" ".join(args))
        return 0
        
    result = subprocess.run(args)
    if result.returncode == 0:
        print(f"Executable compiled: {output_path}")
    return result.returncode


if __name__ == "__main__":
    sys.exit(main())