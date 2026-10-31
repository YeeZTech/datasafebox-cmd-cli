#!/usr/bin/env python3
"""Fail-closed EL8 ELF/loader audit; never executes packaged code.

The explicit runtime directories model the dv wrapper and systemd units, not
an arbitrary build-host LD_LIBRARY_PATH. Only the EL base runtime is external.
"""
import argparse
from dataclasses import dataclass, field
import os
from pathlib import Path
import re
import struct
import subprocess
import sys

LIMITS = {"GLIBC": (2, 28), "GLIBCXX": (3, 4, 25),
          "CXXABI": (1, 3, 11), "GCC": (7, 0, 0)}
EXCEPTIONS = {"CXXABI_FLOAT128", "CXXABI_TM_1"}
MACHINES = {"x64": 62, "x86_64": 62, "arm64": 183, "aarch64": 183}
BASE_LIBS = {
    "libc.so.6", "libm.so.6", "libpthread.so.0", "libdl.so.2", "librt.so.1",
    "libresolv.so.2", "libutil.so.1", "libanl.so.1", "libgcc_s.so.1", "libstdc++.so.6",
    "ld-linux-x86-64.so.2", "ld-linux-aarch64.so.1",
}
VERSION = re.compile(r"(?:GLIBCXX|GLIBC|CXXABI|GCC)_[A-Za-z0-9_.]+")


class AuditError(ValueError):
    pass


@dataclass
class Elf:
    path: Path
    needed: list = field(default_factory=list)
    soname: str = ""
    rpath: object = None
    runpath: object = None
    versions: set = field(default_factory=set)
    verneed: dict = field(default_factory=dict)
    kind: int = 3


def check_version(tag):
    if tag in EXCEPTIONS:
        return
    namespace, _, number = tag.partition("_")
    if namespace not in LIMITS:
        return
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+)+", number):
        raise AuditError("unsupported required symbol version: " + tag)
    value = tuple(map(int, number.split(".")))
    limit = LIMITS[namespace]
    width = max(len(value), len(limit))
    if value + (0,) * (width - len(value)) > limit + (0,) * (width - len(limit)):
        raise AuditError("required symbol exceeds EL8 baseline: " + tag)


def parse_dynamic(text):
    heading = re.search(r"Dynamic section at offset .* contains (\d+) entries:", text)
    if not heading:
        raise AuditError("missing/malformed dynamic section")
    rows = re.findall(r"^[ \t]*(0x[0-9a-fA-F]+)[ \t]+\(([^)]+)\)[ \t]*(.*)$", text, re.M)
    if not rows or len(rows) != int(heading.group(1)):
        raise AuditError("truncated/malformed dynamic table")
    result = {"needed": [], "soname": "", "rpath": None, "runpath": None}
    for raw, name, value in rows:
        if int(raw, 16) in (35, 36, 37) or "RELR" in name.upper() or re.search(
                r"unknown:\s*(?:0x)?(?:23|24|25)\b", name, re.I):
            raise AuditError("RELR dynamic tag is not supported by EL8")
        if name in ("NEEDED", "SONAME", "RPATH", "RUNPATH"):
            match = re.search(r"\[([^\]]*)\]\s*$", value)
            if not match or not match.group(1):
                raise AuditError("malformed " + name + " dynamic entry")
            item = match.group(1)
            if name in ("NEEDED", "SONAME") and ("/" in item or not re.fullmatch(r"[A-Za-z0-9_+.-]+", item)):
                raise AuditError("unsafe dependency name: " + item)
            key = name.lower()
            if key == "needed":
                result[key].append(item)
            elif result[key] not in (None, ""):
                raise AuditError("duplicate " + name)
            else:
                result[key] = item
    if not any(int(raw, 16) == 0 and name == "NULL" for raw, name, _ in rows):
        raise AuditError("unterminated dynamic table")
    return result


def parse_dynsym(text):
    heading = re.search(r"Symbol table '\.dynsym' contains (\d+) entries:", text)
    if not heading:
        raise AuditError("missing dynamic symbol table")
    rows = re.findall(r"^[ \t]*(\d+):[ \t]+([0-9a-fA-F]+)[ \t]+(0x[0-9a-fA-F]+|[0-9]+)[ \t]+(\S+)[ \t]+(\S+)[ \t]+(\S+)[ \t]+(\S+)(?:[ \t]+(.*))?$", text, re.M)
    if len(rows) != int(heading.group(1)) or len(rows) <= 1:
        raise AuditError("empty/truncated dynamic symbol table")
    if [int(row[0]) for row in rows] != list(range(len(rows))):
        raise AuditError("malformed dynamic symbol indices")
    if not any(row[7] and row[7].strip() for row in rows[1:]):
        raise AuditError("NULL-only dynamic symbol table")
    versions = set()
    for row in rows:
        if not re.fullmatch(r"UND|ABS|COM|[0-9]+", row[6]):
            raise AuditError("malformed dynamic symbol section index: " + row[6])
        if row[6] == "UND":
            # An unversioned symbol whose name happens to be GLIBC_2.xx is
            # not a version requirement. Only readelf's @version suffix is.
            match = re.search(r"@((?:GLIBCXX|GLIBC|CXXABI|GCC)_[A-Za-z0-9_.]+)(?:\s+\(\d+\))?$", row[7] or "")
            if match:
                versions.add(match.group(1))
    return versions


def parse_verneed(text):
    needs = {}
    section = None
    owner = None
    remaining = expected = seen = 0

    def finish():
        if remaining or (section is not None and seen != expected):
            raise AuditError("truncated version-information section")

    for line in text.splitlines():
        if not line.strip():
            continue
        if line.startswith("No version information"):
            if line != "No version information found in this file." or section is not None:
                raise AuditError("malformed readelf version information")
            section = "none"
            continue
        if line.startswith("Version "):
            finish()
            match = re.fullmatch(r"Version (symbols|needs|definition) section '[^']+' contains (\d+) entr(?:y|ies):", line)
            if not match or int(match.group(2)) <= 0 or section == "none":
                raise AuditError("malformed version-information heading")
            section, expected, seen = match.group(1), int(match.group(2)), 0
            owner = None
            continue
        if section is None or section == "none":
            raise AuditError("data outside version-information section")
        if re.fullmatch(r"\s*Addr:\s*(?:0x)?[0-9a-fA-F]+\s+Offset:\s*0x[0-9a-fA-F]+\s+Link:\s*\d+\s+\([^)]*\)", line):
            continue
        if section == "symbols":
            match = re.fullmatch(r"\s*([0-9a-fA-F]+):\s*(.*)", line)
            if not match or int(match.group(1), 16) != seen:
                raise AuditError("malformed version-symbol row")
            values = re.findall(r"[0-9a-fA-F]+h?\s*\([^()]+\)", match.group(2))
            residue = re.sub(r"[0-9a-fA-F]+h?\s*\([^()]+\)", "", match.group(2))
            if not values or residue.strip():
                raise AuditError("malformed version-symbol entries")
            seen += len(values)
        elif section == "needs":
            match = re.fullmatch(r"\s*(?:0x)?[0-9a-fA-F]+:\s*Version:\s*1\s+File:\s*([A-Za-z0-9_+.-]+)\s+Cnt:\s*(\d+)", line)
            if match:
                if remaining:
                    raise AuditError("truncated version-needs record")
                owner, remaining = match.group(1), int(match.group(2))
                if not remaining:
                    raise AuditError("empty version-needs record")
                needs.setdefault(owner, set())
                seen += 1
            else:
                match = re.fullmatch(r"\s*(?:0x)?[0-9a-fA-F]+:\s*Name:\s*(\S+)\s+Flags:.*\s+Version:\s*\d+", line)
                if not match or owner is None or remaining <= 0:
                    raise AuditError("malformed version-needs record")
                needs[owner].add(match.group(1))
                remaining -= 1
        else:  # Definitions are validated structurally, never ABI requirements.
            match = re.fullmatch(r"\s*(?:0x)?[0-9a-fA-F]+:\s*Rev:\s*1\s+Flags:.*\s+Index:\s*\d+\s+Cnt:\s*(\d+)\s+Name:\s*\S+", line)
            if match:
                if remaining or int(match.group(1)) <= 0:
                    raise AuditError("malformed version-definition record")
                remaining = int(match.group(1)) - 1
                seen += 1
            elif re.fullmatch(r"\s*(?:0x)?[0-9a-fA-F]+:\s*Parent\s+\d+:\s*\S+", line) and remaining > 0:
                remaining -= 1
            else:
                raise AuditError("malformed version-definition record")
        if seen > expected:
            raise AuditError("too many version-information entries")
    finish()
    if section is None:
        raise AuditError("empty readelf version information")
    return needs


def readelf(path, option, program="readelf"):
    try:
        result = subprocess.run([program, "-W", option, str(path)], text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                env=dict(os.environ, LC_ALL="C"), check=False)
    except OSError as exc:
        raise AuditError("cannot run readelf: " + str(exc)) from exc
    if result.returncode or result.stderr.strip():
        raise AuditError("readelf failed for {}: {}".format(path, result.stderr.strip()))
    return result.stdout


def inspect(path, arch, program="readelf"):
    with path.open("rb") as stream:
        header = stream.read(64)
    if len(header) != 64 or header[:7] != b"\x7fELF\x02\x01\x01" or header[7] not in (0, 3):
        raise AuditError("expected ELF64 little-endian v1, OSABI 0/3: " + str(path))
    kind, machine, version = struct.unpack_from("<HHI", header, 16)
    if kind not in (2, 3) or machine != MACHINES[arch] or version != 1:
        raise AuditError("wrong ELF type/machine/version: " + str(path))
    if struct.unpack_from("<H", header, 52)[0] != 64:
        raise AuditError("invalid ELF header size: " + str(path))
    try:
        dynamic = parse_dynamic(readelf(path, "--dynamic", program))
    except AuditError as exc:
        raise AuditError("{}: {}".format(path, exc)) from exc
    versions = parse_dynsym(readelf(path, "--dyn-syms", program))
    needs = parse_verneed(readelf(path, "--version-info", program))
    for tags in needs.values():
        versions.update(tags)
    for tag in versions:
        check_version(tag)
    if any(name not in dynamic["needed"] for name in needs):
        raise AuditError("version-needs provider absent from DT_NEEDED: " + str(path))
    return Elf(path, versions=versions, verneed=needs, kind=kind, **dynamic)


def contained(path, root):
    try:
        path.relative_to(root)
        return True
    except ValueError:
        return False


def search_paths(value, consumer, root):
    if value is None:
        return []
    paths = []
    for item in value.split(":"):
        # No CWD, absolute build paths, unknown loader tokens or root escapes.
        if not re.match(r"^\$(?:ORIGIN|\{ORIGIN\})(?:/|$)", item):
            raise AuditError("RPATH/RUNPATH must be origin-relative: " + item)
        expanded = re.sub(r"^\$(?:ORIGIN|\{ORIGIN\})", lambda _: str(consumer.parent), item)
        if "$" in expanded:
            raise AuditError("unsupported loader token: " + item)
        path = Path(expanded).resolve()
        if not contained(path, root):
            raise AuditError("RPATH/RUNPATH escapes package: " + item)
        paths.append(path)
    return paths


def audit_tree(root, arch, runtime_lib_dirs=(), required_binaries=(), program="readelf", dlopen_roots=()):
    root = Path(root).resolve()
    if not root.is_dir():
        raise AuditError("package root is not a directory")
    runtime = []
    for item in runtime_lib_dirs:
        path = (root / str(item).lstrip("/")).resolve()
        if not contained(path, root) or not path.is_dir():
            raise AuditError("invalid runtime library directory: " + str(item))
        runtime.append(path)
    objects = {}
    for directory, dirs, files in os.walk(root, followlinks=False):
        for name in dirs + files:
            path = Path(directory) / name
            if path.is_symlink() and (not path.exists() or not contained(path.resolve(), root)):
                raise AuditError("broken/escaping symlink: " + str(path))
        for name in files:
            path = Path(directory) / name
            if path.is_symlink():
                continue
            with path.open("rb") as stream:
                magic = stream.read(4)
            if magic != b"\x7fELF":
                continue
            if name in BASE_LIBS or re.match(r"(?:libc-|libm-|ld-|libpthread-|libstdc\+\+|libgcc_s)", name):
                raise AuditError("base runtime must not be bundled: " + str(path))
            objects[path.resolve()] = inspect(path, arch, program)
    if not objects:
        raise AuditError("no ELF objects in package")
    roots = {path for path, elf in objects.items() if elf.kind == 2}
    for label, entries in (("required ELF binary", required_binaries), ("declared dlopen root", dlopen_roots)):
        for item in entries:
            path = (root / str(item).lstrip("/")).resolve()
            if not contained(path, root) or path not in objects:
                raise AuditError("missing " + label + ": " + str(item))
            roots.add(path)
    rpaths, runpaths = {}, {}
    for path, elf in objects.items():
        rpaths[path] = search_paths(elf.rpath, path, root)
        runpaths[path] = search_paths(elf.runpath, path, root)
        if elf.soname in BASE_LIBS:
            raise AuditError("base runtime SONAME must not be bundled: " + elf.soname)
    external = {}
    # Inspect every ELF above, but resolve dependencies only for executable and
    # explicitly declared dlopen roots. A transitive DSO is not an independent
    # load root: doing so would discard its executable's inherited DT_RPATH.
    for entry in roots:
        loaded = {}
        visited = set()
        queue = [(entry, ())]
        while queue:
            path, inherited = queue.pop(0)
            if path in visited:
                continue
            visited.add(path)
            elf = objects[path]
            own_rpath = rpaths[path] if elf.runpath is None else []
            ancestors = tuple(own_rpath) + inherited
            search = (list(ancestors) if elf.runpath is None else []) + runtime + runpaths[path]
            for name in elf.needed:
                provider = loaded.get(name)
                if provider is None:
                    for directory in search:
                        candidate = directory / name
                        if candidate.exists():
                            provider = candidate.resolve()
                            if not contained(provider, root) or provider not in objects:
                                raise AuditError("dependency is not a packaged ELF: " + str(candidate))
                            break
                if provider is not None:
                    if name in BASE_LIBS:
                        raise AuditError("base runtime must not be bundled: " + name)
                    loaded[name] = provider
                    queue.append((provider, ancestors))
                elif name in BASE_LIBS:
                    wrong_loader = (name.startswith("ld-linux-") and name != (
                        "ld-linux-x86-64.so.2" if MACHINES[arch] == 62 else "ld-linux-aarch64.so.1"))
                    if wrong_loader:
                        raise AuditError("wrong architecture loader: " + name)
                    external.setdefault(name, set()).update(elf.verneed.get(name, set()))
                else:
                    raise AuditError("unreachable dependency {} needed by {}".format(name, path.relative_to(root)))
    return objects, external


def rpm_requires(external):
    # RPM's ELF capabilities express actual required versions, not merely the
    # presence of a package named glibc. Private bundled libraries stay private.
    result = {"glibc >= 2.28", "libstdc++ >= 8.0.0", "libgcc >= 8.0.0"}
    for name, versions in external.items():
        result.add(name + "()(64bit)")
        for tag in versions:
            if not re.fullmatch(r"[A-Za-z0-9_.]+", tag):
                raise AuditError("unsafe RPM symbol version: " + tag)
            result.add(name + "(" + tag + ")(64bit)")
    return sorted(result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--arch", choices=sorted(MACHINES), required=True)
    parser.add_argument("--runtime-lib-dir", action="append", default=[])
    parser.add_argument("--require-binary", action="append", default=[])
    parser.add_argument("--dlopen-root", action="append", default=[])
    parser.add_argument("--readelf", default="readelf")
    parser.add_argument("--rpm-requires", type=Path)
    parser.add_argument("--verify-rpm-requires", type=Path)
    args = parser.parse_args()
    try:
        objects, external = audit_tree(args.root, args.arch, args.runtime_lib_dir,
                                       args.require_binary, args.readelf, args.dlopen_root)
        requires = rpm_requires(external)
        if args.rpm_requires:
            args.rpm_requires.write_text("\n".join(requires) + "\n", encoding="utf-8")
        if args.verify_rpm_requires:
            actual = set(args.verify_rpm_requires.read_text(encoding="utf-8").splitlines())
            missing = set(requires) - actual
            if missing:
                raise AuditError("RPM lost runtime Requires: " + ", ".join(sorted(missing)))
        print("EL8 ABI/loader audit passed: {} ELF objects".format(len(objects)))
    except (AuditError, OSError) as exc:
        parser.exit(1, "ERROR: {}\n".format(exc))


if __name__ == "__main__":
    main()
