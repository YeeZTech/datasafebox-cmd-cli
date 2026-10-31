#!/usr/bin/env python3
"""Portable readelf fixtures plus optional real-tool smoke coverage."""
import importlib.util
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch

SPEC = importlib.util.spec_from_file_location("check_elf_abi", Path(__file__).with_name("check_elf_abi.py"))
abi = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(abi)
DYNSYM = """Symbol table '.dynsym' contains 2 entries:
   Num:    Value          Size Type    Bind   Vis      Ndx Name
     0: 0000000000000000     0 NOTYPE  LOCAL  DEFAULT  UND
     1: 0000000000000000     0 FUNC    GLOBAL DEFAULT  UND puts@GLIBC_2.2.5 (2)
"""
NO_VERSIONS = "No version information found in this file.\n"


def dynamic(needed=(), rpath=None, runpath=None, extra=()):
    rows = ["0x0000000000000001 (NEEDED) Shared library: [{}]".format(n) for n in needed]
    if rpath is not None:
        rows.append("0x000000000000000f (RPATH) Library rpath: [{}]".format(rpath))
    if runpath is not None:
        rows.append("0x000000000000001d (RUNPATH) Library runpath: [{}]".format(runpath))
    rows.extend(extra)
    rows.append("0x0000000000000000 (NULL) 0x0")
    return "Dynamic section at offset 0x100 contains {} entries:\n{}\n".format(len(rows), "\n".join(rows))


def verneed(tag="GLIBC_2.2.5", owner="libc.so.6"):
    return """Version needs section '.gnu.version_r' contains 1 entry:
  Addr: 0x000000001000 Offset: 0x001000 Link: 4 (.dynstr)
  000000: Version: 1 File: {} Cnt: 1
  0x0010: Name: {} Flags: none Version: 2
""".format(owner, tag)


class ElfAudit(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="elf-audit-test.")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.outputs = {}
        self.mock = patch.object(abi, "readelf", side_effect=lambda path, opt, program: self.outputs[path][opt])
        self.mock.start()
        self.addCleanup(self.mock.stop)

    def elf(self, name, needed=("libc.so.6",), rpath=None, runpath=None, version=None, kind=None):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        if kind is None:
            kind = 2 if name.startswith("bin/") else 3
        header = bytearray(64)
        header[:8] = b"\x7fELF\x02\x01\x01\x00"
        struct.pack_into("<HHI", header, 16, kind, 62, 1)
        struct.pack_into("<H", header, 52, 64)
        path.write_bytes(header)
        self.outputs[path.resolve()] = {
            "--dynamic": dynamic(needed, rpath, runpath), "--dyn-syms": DYNSYM,
            "--version-info": verneed(version) if version else (verneed() if "libc.so.6" in needed else NO_VERSIONS),
        }
        return path

    def audit(self, runtime=()):
        return abi.audit_tree(self.root, "x64", runtime)

    def test_baseline_and_manual_symbol_requires(self):
        self.elf("bin/dv", ("libprivate.so", "libc.so.6"))
        self.elf("lib/libprivate.so")
        objects, external = self.audit(("lib",))
        self.assertEqual(len(objects), 2)
        requires = abi.rpm_requires(external)
        self.assertIn("libc.so.6(GLIBC_2.2.5)(64bit)", requires)
        self.assertNotIn("libprivate.so()(64bit)", requires)
        self.assertIn("glibc >= 2.28", requires)

    def test_all_symbol_floors_and_legitimate_exceptions(self):
        for good in ("GLIBC_2.28", "GLIBCXX_3.4.25", "CXXABI_1.3.11", "GCC_7.0.0", "CXXABI_FLOAT128", "CXXABI_TM_1"):
            abi.check_version(good)
        for bad in ("GLIBC_2.29", "GLIBCXX_3.4.26", "CXXABI_1.3.12", "GCC_7.0.1", "GLIBC_PRIVATE", "GLIBC_ABI_DT_RELR", "CXXABI_FLOAT128_2", "CXXABI_TM_2"):
            with self.subTest(bad=bad), self.assertRaises(abi.AuditError):
                abi.check_version(bad)

    def test_verneed_only_new_version_and_relr(self):
        path = self.elf("bin/dv")
        for tag in ("GLIBC_2.34", "GLIBC_ABI_DT_RELR", "GLIBCXX_3.4.26"):
            self.outputs[path]["--version-info"] = verneed(tag)
            with self.subTest(tag=tag), self.assertRaises(abi.AuditError):
                self.audit()

    def test_undefined_symbols_not_definitions(self):
        path = self.elf("bin/dv")
        self.outputs[path]["--dyn-syms"] = DYNSYM.replace("UND puts@GLIBC_2.2.5", "12 puts@@GLIBC_99.0")
        self.outputs[path]["--version-info"] += "Version definition section '.gnu.version_d' contains 1 entry:\n  000000: Rev: 1 Flags: none Index: 2 Cnt: 1 Name: GLIBC_99.0\n"
        self.audit()
        self.outputs[path]["--dyn-syms"] = DYNSYM.replace("GLIBC_2.2.5", "GLIBC_2.29")
        with self.assertRaises(abi.AuditError):
            self.audit()

    def test_relr_dynamic_named_numeric_and_unknown(self):
        for row in ("0x0000000000000024 (RELR) 0x100", "0x0000000000000023 (RELRSZ) 8",
                    "0x0000000000000025 (RELRENT) 8", "0x0000000000007777 (unknown: 23) 8",
                    "0x0000000000007777 (unknown: 24) 8", "0x0000000000007777 (unknown: 25) 8"):
            with self.subTest(row=row), self.assertRaises(abi.AuditError):
                abi.parse_dynamic(dynamic(extra=(row,)))

    def test_bad_headers_and_empty_dynsym(self):
        path = self.elf("bin/dv")
        original = path.read_bytes()
        for offset, value in ((4, 1), (5, 2), (6, 0), (7, 9), (16, 1), (18, 183), (20, 0), (52, 0)):
            data = bytearray(original)
            data[offset] = value
            path.write_bytes(data)
            with self.subTest(offset=offset), self.assertRaises(abi.AuditError):
                self.audit()
        path.write_bytes(original)
        for text in ("", "Symbol table '.dynsym' contains 0 entries:\n", "Symbol table '.dynsym' contains 1 entry:\n     0: 0000000000000000 0 NOTYPE LOCAL DEFAULT UND\n", DYNSYM.replace("2 entries", "3 entries"), DYNSYM.replace("puts@GLIBC_2.2.5 (2)", "")):
            self.outputs[path]["--dyn-syms"] = text
            with self.subTest(dynsym=text), self.assertRaises(abi.AuditError):
                self.audit()

    def test_osabi_linux_and_arm64(self):
        path = self.elf("bin/dv")
        data = bytearray(path.read_bytes())
        data[7] = 3
        struct.pack_into("<H", data, 18, 183)
        path.write_bytes(data)
        abi.audit_tree(self.root, "arm64")

    def test_dynamic_empty_readelf_value_preserves_following_row(self):
        # GNU readelf emits this blank BIND_NOW row before FLAGS_1 in the real SDK.
        output = """Dynamic section at offset 0x25000 contains 3 entries:
 0x0000000000000018 (BIND_NOW)
 0x000000006ffffffb (FLAGS_1)            Flags: NOW
 0x0000000000000000 (NULL)               0x0
"""
        self.assertEqual(abi.parse_dynamic(output), {
            "needed": [], "soname": "", "rpath": None, "runpath": None,
        })

    def test_dynamic_parse_error_includes_elf_path(self):
        path = self.elf("bin/dv")
        self.outputs[path.resolve()]["--dynamic"] = dynamic().replace(
            "contains 1 entries", "contains 2 entries"
        )
        with self.assertRaises(abi.AuditError) as caught:
            abi.inspect(path, "x64")
        self.assertIn(str(path), str(caught.exception))

    def test_version_symbol_addr_without_0x_prefix(self):
        # EL8 GNU readelf omits 0x on Addr in its version-symbol heading.
        info = """Version symbols section '.gnu.version' contains 1 entry:
 Addr: 0000000000006038  Offset: 0x006038  Link: 1 (.dynsym)
 000:   0 (*local*)
"""
        self.assertEqual(abi.parse_verneed(info), {})

    def test_malformed_readelf_data(self):


        for text in ("", "No dynamic section", dynamic().replace("1 entries", "2 entries")):
            with self.assertRaises(abi.AuditError):
                abi.parse_dynamic(text)
        for text in ("", "garbage", verneed().replace("Cnt: 1", "Cnt: 2"), verneed().replace("1 entry", "2 entries"), verneed().replace("Name:", "Broken:")):
            with self.assertRaises(abi.AuditError):
                abi.parse_verneed(text)

    def test_readelf_failure_is_fatal(self):
        self.mock.stop()
        self.elf("bin/dv")
        for result in (subprocess.CompletedProcess([], 1, "", "bad ELF"), subprocess.CompletedProcess([], 0, dynamic(), "readelf: warning")):
            with patch.object(abi.subprocess, "run", return_value=result), self.assertRaises(abi.AuditError):
                self.audit()

    def test_unreachable_same_name_provider(self):
        self.elf("bin/dv", ("libprivate.so",))
        self.elf("hidden/libprivate.so")
        (self.root / "lib").mkdir()
        with self.assertRaisesRegex(abi.AuditError, "unreachable"):
            self.audit(("lib",))

    def test_missing_transitive_dependency(self):
        self.elf("bin/dv", ("liba.so",))
        self.elf("lib/liba.so", ("libmissing.so",))
        with self.assertRaisesRegex(abi.AuditError, "libmissing"):
            self.audit(("lib",))

    def test_runpath_is_not_inherited(self):
        self.elf("bin/dv", ("liba.so",), runpath="$ORIGIN/../hidden")
        self.elf("hidden/liba.so", ("libb.so",))
        self.elf("hidden/libb.so")
        with self.assertRaisesRegex(abi.AuditError, "libb"):
            self.audit()

    def test_origin_runpath_and_runtime_directory(self):
        self.elf("bin/dv", ("liba.so",), runpath="$ORIGIN/../lib")
        self.elf("lib/liba.so", ("libb.so",), runpath="${ORIGIN}")
        self.elf("lib/libb.so")
        self.audit()
        self.audit(("lib",))

    def test_inherited_rpath_resolves_executable_closure(self):
        # Libraries have their own paths for independent dlopen checks, while
        # the executable RPATH provides transitive lookup in its own closure.
        self.elf("bin/dv", ("liba.so",), rpath="$ORIGIN/../lib")
        self.elf("lib/liba.so", ("libb.so",), rpath="$ORIGIN")
        self.elf("lib/libb.so")
        self.audit()

    def test_rpath_escape_cwd_and_unknown_tokens(self):
        path = self.elf("bin/dv")
        for value in ("/usr/local/lib", "$ORIGIN/../../outside", ":$ORIGIN", "$LIB", "$ORIGIN/$PLATFORM"):
            self.outputs[path]["--dynamic"] = dynamic(("libc.so.6",), runpath=value)
            with self.subTest(value=value), self.assertRaises(abi.AuditError):
                self.audit()

    def test_review_malformed_version_sections_fail_closed(self):
        for text in (
            "Version symbols section '.gnu.version' contains 9 entries:\n [truncated]\n",
            "Version need section '.gnu.version_r' contains 1 entry:\n  Name: GLIBC_2.34 Flags: none Version: 2\n",
            "Version definition section '.gnu.version_d' contains 2 entries:\n  000000: Rev: 1 Flags: BASE Index: 1 Cnt: 1 Name: libfixture.so\n",
        ):
            with self.subTest(text=text), self.assertRaises(abi.AuditError):
                abi.parse_verneed(text)
        valid_symbols_then_malformed_needs = """Version symbols section '.gnu.version' contains 2 entries:
 Addr: 0x000000000100 Offset: 0x000100 Link: 4 (.dynsym)
 000: 0 (*local*) 2 (GLIBC_2.2.5)
Version need section '.gnu.version_r' contains 1 entry:
  000000: Version: 1 File: libc.so.6 Cnt: 1
  0x0010: Name: GLIBC_2.34 Flags: none Version: 2
"""
        with self.assertRaises(abi.AuditError):
            abi.parse_verneed(valid_symbols_then_malformed_needs)

    def test_review_dynsym_ndx_and_real_version_suffix(self):
        with self.assertRaises(abi.AuditError):
            abi.parse_dynsym(DYNSYM.replace("UND puts@GLIBC_2.2.5", "UNDEF puts@GLIBC_2.34"))
        self.assertEqual(abi.parse_dynsym(DYNSYM.replace("puts@GLIBC_2.2.5 (2)", "GLIBC_2.29")), set())
        self.assertEqual(abi.parse_dynsym(DYNSYM.replace("     0 FUNC", " 0x100000 FUNC")), {"GLIBC_2.2.5"})

    def test_review_inherited_executable_rpath_not_rechecked_as_dlopen(self):
        (self.root / "lib").mkdir()
        self.elf("bin/dv", ("liba.so",), rpath="$ORIGIN/../plugins")
        self.elf("plugins/liba.so", ("libb.so",))
        self.elf("plugins/libb.so")
        self.audit(("lib",))

    def test_orphan_dependency_is_checked_only_for_declared_dlopen_root(self):
        self.elf("bin/dv")
        orphan = self.elf("plugins/libplugin.so", ("libmissing.so",))
        objects, _ = self.audit()
        self.assertIn(orphan.resolve(), objects)
        with self.assertRaisesRegex(abi.AuditError, "libmissing"):
            abi.audit_tree(self.root, "x64", dlopen_roots=("plugins/libplugin.so",))

    def test_dlopen_root_cli_option(self):
        with patch.object(abi, "audit_tree", return_value=({}, {})) as audit:
            with patch.object(abi.sys, "argv", [
                "check_elf_abi.py", str(self.root), "--arch", "x64",
                "--dlopen-root", "plugins/libplugin.so",
            ]):
                abi.main()
        audit.assert_called_once_with(
            self.root, "x64", [], [], "readelf", ["plugins/libplugin.so"]
        )

    def test_review_valid_symbol_and_definition_tables(self):
        info = """Version symbols section '.gnu.version' contains 2 entries:
 Addr: 0x000000000100 Offset: 0x000100 Link: 4 (.dynsym)
 000: 0 (*local*) 2 (GLIBC_2.2.5)
Version definition section '.gnu.version_d' contains 1 entry:
 Addr: 0x000000000200 Offset: 0x000200 Link: 5 (.dynstr)
 000000: Rev: 1 Flags: BASE Index: 1 Cnt: 1 Name: libfixture.so
"""
        self.assertEqual(abi.parse_verneed(info + verneed()), {"libc.so.6": {"GLIBC_2.2.5"}})

    def test_escaping_symlink(self):
        self.elf("bin/dv")
        try:
            (self.root / "escape").symlink_to(self.root.parent, target_is_directory=True)
        except OSError as exc:
            self.skipTest("symlinks unavailable: " + str(exc))
        with self.assertRaisesRegex(abi.AuditError, "symlink"):
            self.audit()

    def test_base_runtime_never_bundled_and_required_binaries(self):
        self.elf("lib/libstdc++.so.6")
        with self.assertRaisesRegex(abi.AuditError, "base runtime"):
            self.audit()
        (self.root / "lib/libstdc++.so.6").unlink()
        self.elf("bin/dv")
        with self.assertRaisesRegex(abi.AuditError, "missing required ELF"):
            abi.audit_tree(self.root, "x64", required_binaries=("bin/dvwebd",))


class RealElfSmoke(unittest.TestCase):
    def test_native_elf_inspection(self):
        compiler, readelf = shutil.which("cc"), shutil.which("readelf")
        if not compiler or not readelf:
            self.skipTest("host C compiler/readelf unavailable; native EL8 build is not validated")
        with tempfile.TemporaryDirectory(prefix="elf-native-test.") as work:
            source, binary = Path(work) / "main.c", Path(work) / "smoke"
            source.write_text('#include <stdio.h>\nint main(void) { return puts("hello") < 0; }\n', encoding="utf-8")
            subprocess.run([compiler, str(source), "-o", str(binary)], check=True)
            # Host may be newer than EL8; the audit must reject that rather than
            # lowering its baseline for the test.
            try:
                abi.inspect(binary, "arm64" if __import__("platform").machine() == "aarch64" else "x64")
            except abi.AuditError as exc:
                self.assertIn("exceeds EL8 baseline", str(exc))


if __name__ == "__main__":
    unittest.main(verbosity=2)
