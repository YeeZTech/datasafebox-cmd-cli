#!/usr/bin/env python3
"""Disposable packaging fixtures using a host C compiler, not real kernel builds.

No DKMS, installed files or devices are touched.

Run: python3 -I tools/test_pkg_stage.py
"""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
KERNEL_SOURCE = Path(os.environ.get("TRAMMEL_TEST_SOURCE_DIR", ROOT / "trammel_lkm"))
API_PROBES = (
    "FT_LSM_HAS_HLIST", "FT_LSM_FILE_OPEN_HAS_CRED", "FT_TASK_KILL_USES_KERNEL_SIGINFO",
    "FT_TASK_WORK_HAS_NOTIFY_MODE", "FT_LSM_XATTR_HAS_IDMAP", "FT_LSM_XATTR_HAS_USERNS",
    "FT_LSM_SETATTR_HAS_IDMAP", "FT_HAS_ACL_HOOKS",
)
OVERRIDES = {
    "DVAGENT_HASH_OVERRIDE": "a" * 64,
    "DVAGENT_PATH_OVERRIDE": "/approved/dvagentd",
    "MKFS_EXT4_HASH_OVERRIDE": "b" * 64,
    "MKFS_EXT4_PATH_OVERRIDE": "/usr/sbin/mke2fs",
    "BLKID_HASH_OVERRIDE": "c" * 64,
    "BLKID_PATH_OVERRIDE": "/usr/sbin/blkid",
}
PROBES = ("FT_LSM_HAS_FILE_IOCTL", "FT_LSM_HAS_FILE_IOCTL_COMPAT")
GENL_PROBES = (
    "FT_GENL_HAS_MCAST_FLAGS", "FT_GENL_HAS_MCAST_CAP_SYS_ADMIN",
    "FT_GENL_HAS_FILTERED_MULTICAST",
)
AUDIT_PROBES = (
    "FT_IOCTL_AUDITED_ANOLIS_SHARED", "FT_LSM_IOCTL_COMPAT_HEAD_PRESENT",
    "FT_LSM_IOCTL_COMPAT_UNION_PRESENT",
)
DIRECTORY_PROBE = "FT_LSM_HAS_DIRECTORY_TOPOLOGY"
TOPOLOGY_HOOKS = ("sb_mount", "sb_umount", "sb_pivotroot", "move_mount")
KERNEL_APIS = ("dm_get_md", "dm_put", "deny_write_access", "allow_write_access", "fput")


def run_stage(script, *args):
    bash = shutil.which("bash")
    if os.name == "nt":
        # Windows' system32/bash.exe is a WSL launcher, not Git Bash.
        git = shutil.which("git")
        candidate = Path(git).resolve().parents[1] / "bin/bash.exe" if git else None
        if candidate and candidate.is_file():
            bash = str(candidate)
    if not bash:
        raise unittest.SkipTest("Bash unavailable")
    return subprocess.run(
        [bash, "--noprofile", "--norc", "-c",
         'set -euo pipefail\nROOT_DIR="$1"\nVERSION=9.8.7\n'
         'source "${ROOT_DIR}/tools/lib/pkg_stage.sh"\nshift\n' + script,
         "pkg-stage-test", ROOT.as_posix(), *[a.as_posix() if isinstance(a, Path) else str(a) for a in args]],
        check=True, text=True, encoding="utf-8", stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        env=dict(os.environ, PYTHON=Path(sys.executable).as_posix()),
    ).stdout


class PackagingContract(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="trammel-packaging-test.")
        self.addCleanup(temp.cleanup)
        self.work = Path(temp.name)

    def write_makefile(self):
        run_stage('DKMS_STAGE_SOURCE_DIR="$1"\nwrite_bundled_trammel_makefile', self.work)
        return (self.work / "Makefile").read_text(encoding="utf-8")

    def make_contract(self, **variables):
        if not shutil.which("make"):
            self.skipTest("host make unavailable")
        # Fake kbuild's probe evaluator: inspect the generated command, never compile.
        query = self.work / "query.mk"
        query.write_text(
            "try-run = $(info PROBE=$(1))$(if $(and $(TEST_MISSING_HOOK),$(findstring ->$(TEST_MISSING_HOOK),$(1))),0,$(if $(findstring file_ioctl_compat,$(1)),$(TEST_COMPAT),$(TEST_NATIVE)))\n"
            "include " + str(self.work / "Makefile") + '\n'
            "$(info FLAGS=$(EXTRA_CFLAGS))\n$(info HOOK_FLAGS=$(ccflags-y))\n"
            ".PHONY: print-contract\nprint-contract:; @:\n", encoding="utf-8",
        )
        env = os.environ.copy()
        for name in ("MAKEFLAGS", "MFLAGS", "KERNELRELEASE", "EXTRA_CFLAGS", "ccflags-y", *OVERRIDES):
            env.pop(name, None)
        return subprocess.run(
            ["make", "-rR", "--no-print-directory", "-f", str(query), "print-contract",
             *[f"{key}={value}" for key, value in variables.items()]],
            check=True, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env,
        ).stdout

    def real_probe_contract(self, makefile, missing_hook=None, missing_owner=None):
        compiler = shutil.which("cc")
        if not compiler:
            self.skipTest("host C compiler unavailable")
        hooks = ("file_ioctl", "file_ioctl_compat", *TOPOLOGY_HOOKS)
        kernel_root = self.work / "real-kernel"
        include_root = kernel_root / "include"
        lsm_header = include_root / "linux/lsm_hooks.h"
        lsm_header.parent.mkdir(parents=True, exist_ok=True)
        head_fields = [
            hook for hook in hooks
            if not (hook == missing_hook and missing_owner == "head")
        ]
        union_fields = [
            hook for hook in hooks
            if not (hook == missing_hook and missing_owner == "union")
        ]
        # Mirror the real LSM member types: the ioctl probes check them exactly.
        header = "struct file;\nstruct hlist_head { void *first; };\n"
        header += "struct security_hook_heads {\n"
        header += "".join(f"    struct hlist_head {hook};\n" for hook in head_fields)
        header += "};\nunion security_list_options {\n"
        header += "".join(
            f"    int (*{hook})(struct file *, unsigned int, unsigned long);\n"
            for hook in union_fields
        )
        header += "};\n"
        lsm_header.write_text(header, encoding="utf-8")

        query = self.work / "real-query.mk"
        tmpout = self.work / "real-kbuild-tmp"
        query.write_text(
            "TMPOUT = " + str(tmpout) + "\n"
            "try-run = $(shell set -e; TMP=$(TMPOUT)/tmp; TMPO=$(TMPOUT)/tmp.o; mkdir -p $(TMPOUT); trap 'rm -rf $(TMPOUT)' EXIT; if ($(1)) >/dev/null 2>&1; then echo \"$(2)\"; else echo \"$(3)\"; fi)\n"
            "KBUILD_CPPFLAGS = -I" + str(include_root) + "\n"
            "KBUILD_CFLAGS =\n"
            "LINUXINCLUDE =\n"
            "srctree = " + str(kernel_root) + "\n"
            "include " + str(makefile) + "\n"
            "$(info HOOK_FLAGS=$(ccflags-y))\n"
            ".PHONY: print-contract\nprint-contract:; @:\n",
            encoding="utf-8",
        )
        env = os.environ.copy()
        for name in ("MAKEFLAGS", "MFLAGS", "KERNELRELEASE", "EXTRA_CFLAGS", "ccflags-y", *OVERRIDES):
            env.pop(name, None)
        result = subprocess.run(
            ["make", "-rR", "--no-print-directory", "-f", str(query), "print-contract",
             "KERNELRELEASE=fixture", f"CC={compiler}"],
            text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        flags = next((line for line in result.stdout.splitlines() if line.startswith("HOOK_FLAGS=")), None)
        self.assertIsNotNone(flags, result.stdout + result.stderr)
        return flags

    def test_real_compiler_ioctl_and_topology_header_probes(self):
        self.write_makefile()
        makefile = self.work / "Makefile"
        complete = self.real_probe_contract(makefile)
        self.assertIn("-DFT_LSM_HAS_FILE_IOCTL=1", complete)
        self.assertIn("-DFT_LSM_HAS_FILE_IOCTL_COMPAT=1", complete)
        self.assertIn("-DFT_LSM_HAS_DIRECTORY_TOPOLOGY=1", complete)

        for hook in ("file_ioctl", "file_ioctl_compat", *TOPOLOGY_HOOKS):
            for owner in ("head", "union"):
                with self.subTest(missing_hook=hook, missing_owner=owner):
                    flags = self.real_probe_contract(makefile, hook, owner)
                    if hook == "file_ioctl":
                        self.assertIn("-DFT_LSM_HAS_FILE_IOCTL=0", flags)
                        self.assertIn("-DFT_LSM_HAS_FILE_IOCTL_COMPAT=1", flags)
                        self.assertIn("-DFT_LSM_HAS_DIRECTORY_TOPOLOGY=1", flags)
                    elif hook == "file_ioctl_compat":
                        self.assertIn("-DFT_LSM_HAS_FILE_IOCTL=1", flags)
                        self.assertIn("-DFT_LSM_HAS_FILE_IOCTL_COMPAT=0", flags)
                        self.assertIn("-DFT_LSM_HAS_DIRECTORY_TOPOLOGY=1", flags)
                    else:
                        self.assertIn("-DFT_LSM_HAS_FILE_IOCTL=1", flags)
                        self.assertIn("-DFT_LSM_HAS_FILE_IOCTL_COMPAT=1", flags)
                        self.assertNotIn("-DFT_LSM_HAS_DIRECTORY_TOPOLOGY", flags)

    def test_raw_guard_keeps_fail_closed_capability_checks(self):
        raw_guard = KERNEL_SOURCE / "raw_guard.c"
        compat = KERNEL_SOURCE / "kernel_compat.h"
        if not raw_guard.is_file() or not compat.is_file():
            self.skipTest("kernel source checkout unavailable")
        source = raw_guard.read_text(encoding="utf-8")
        self.assertIn("!FT_RAW_IOCTL_COVERAGE", source)
        self.assertIn("!IS_ENABLED(CONFIG_BLK_DEV_DM)", source)
        self.assertIn("return -EOPNOTSUPP;", source)
        # raw_guard.c gates on one coverage macro; kernel_compat.h keeps it
        # fail-closed: native ioctl hook plus compat coverage under CONFIG_COMPAT.
        header = " ".join(compat.read_text(encoding="utf-8").replace("\\", " ").split())
        self.assertIn("#define FT_RAW_IOCTL_COVERAGE", header)
        coverage = header.split("#define FT_RAW_IOCTL_COVERAGE", 1)[1].split("#", 1)[0]
        for term in ("FT_LSM_HAS_FILE_IOCTL &&", "!IS_ENABLED(CONFIG_COMPAT)",
                     "FT_LSM_HAS_FILE_IOCTL_COMPAT", "FT_LSM_HAS_SHARED_IOCTL"):
            self.assertIn(term, coverage)
        # The shared-dispatch exception only applies to the audited kernel probe.
        self.assertIn("FT_IOCTL_AUDITED_ANOLIS_SHARED == 1", header)

    def test_helper_overrides_without_baked_fingerprints(self):
        self.write_makefile()
        for variables in ({}, {"KERNELRELEASE": "fixture"}, OVERRIDES):
            default = self.make_contract(**variables)
            for name in OVERRIDES:
                self.assertNotIn(f"-DFT_{name}", default)
        supplied = self.make_contract(KERNELRELEASE="fixture", **OVERRIDES)
        flags = next(line for line in supplied.splitlines() if line.startswith("HOOK_FLAGS="))
        for name, value in OVERRIDES.items():
            self.assertIn("-DFT_" + name + "='\"" + value + "\"'", flags)

    def test_recursive_module_build_preserves_override_strings(self):
        compiler = shutil.which("cc")
        if not compiler:
            self.skipTest("host C compiler unavailable")
        self.write_makefile()
        kdir = self.work / "kbuild"
        kdir.mkdir()
        (kdir / "Makefile").write_text(
            "KERNELRELEASE := fixture\n"
            "try-run = 0\n"
            "srctree := $(CURDIR)\n"
            "include $(M)/Makefile\n"
            ".PHONY: modules\n"
            "modules:\n"
            '\t$(CC) $(ccflags-y) $(EXTRA_CFLAGS) -std=c99 -Wall -Werror "$(CURDIR)/check.c" -o "$(CURDIR)/check"\n'
            '\t"$(CURDIR)/check"\n', encoding="utf-8",
        )
        env = os.environ.copy()
        for name in ("MAKEFLAGS", "MFLAGS", "KERNELRELEASE", "EXTRA_CFLAGS", "ccflags-y", *OVERRIDES):
            env.pop(name, None)
        cases = [{}, OVERRIDES, *({name: value} for name, value in OVERRIDES.items())]
        for makefile in (KERNEL_SOURCE / "Makefile", self.work / "Makefile"):
            with self.subTest(makefile=makefile):
                if not makefile.is_file():
                    self.skipTest("kernel source checkout unavailable")
                for overrides in cases:
                    with self.subTest(overrides=tuple(overrides)):
                        checker = [
                            "#include <string.h>",
                            "#if !defined(FIXTURE_CALLER_CFLAGS) || FIXTURE_CALLER_CFLAGS != 1",
                            "#error Caller EXTRA_CFLAGS lost",
                            "#endif",
                        ]
                        for name in OVERRIDES:
                            if name not in overrides:
                                checker.extend([
                                    f"#ifdef FT_{name}",
                                    f"#error Unexpected FT_{name}",
                                    "#endif",
                                ])
                        checker.append("int main(void) {")
                        for name, value in overrides.items():
                            checker.append(f"if (strcmp(FT_{name}, {json.dumps(value)})) return 1;")
                        checker.extend(["return 0;", "}"])
                        (kdir / "check.c").write_text("\n".join(checker) + "\n", encoding="utf-8")
                        result = subprocess.run(
                            ["make", "-rR", "--no-print-directory", "-C", str(makefile.parent),
                             "module", f"KDIR={kdir}", f"CC={compiler}",
                             "EXTRA_CFLAGS=-DFIXTURE_CALLER_CFLAGS=1",
                             *[f"{name}={value}" for name, value in overrides.items()]],
                            text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env,
                        )
                        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_ioctl_header_facts_and_genetlink_probes(self):
        if not shutil.which("make"):
            self.skipTest("host make unavailable")
        makefile = self.write_makefile()
        self.assertIn(r"\043include <linux/lsm_hooks.h>", makefile)
        self.assertIn("struct security_hook_heads *)0)->$(1)", makefile)
        self.assertIn("union security_list_options *)0)->$(1)", makefile)
        self.assertIn("printf '%b" + chr(92) + "n'", makefile)
        self.assertIn(r"'\043include <linux/lsm_hooks.h>'", makefile)
        self.assertNotIn(r"'\#include", makefile)
        self.assertNotIn("FT_HAS_FILE_IOCTL_COMPAT", makefile)
        self.assertIn("$(CC) $(KBUILD_CPPFLAGS) $(KBUILD_CFLAGS) $(LINUXINCLUDE) -Werror", makefile)
        self.assertNotIn("KERNEL_VERSION", makefile)
        # Header text and bitfield sizes never decide multicast permissions.
        self.assertNotIn("FT_GENL_NO_MCAST_PERM", makefile)
        self.assertNotIn("ft_genetlink_h", makefile)
        for native, compat in ((1, 1), (1, 0), (0, 1), (0, 0)):
            with self.subTest(native=native, compat=compat):
                output = self.make_contract(
                    KERNELRELEASE="5.4.0-backported",
                    TEST_NATIVE=native, TEST_COMPAT=compat,
                )
                self.assertIn(f"-D{PROBES[0]}={native}", output)
                self.assertIn(f"-D{PROBES[1]}={compat}", output)
                self.assertIn("->file_ioctl)", output)
                self.assertIn("->file_ioctl_compat)", output)
                # The fake evaluator answers every probe that does not mention
                # file_ioctl_compat with TEST_NATIVE (the multicast and audit probes).
                self.assertIn(f"-DFT_GENL_HAS_MCAST_FLAGS={native}", output)
                self.assertIn(f"-DFT_GENL_HAS_MCAST_CAP_SYS_ADMIN={native}", output)
                self.assertIn(f"-DFT_IOCTL_AUDITED_ANOLIS_SHARED={native}", output)
                self.assertIn(f"-DFT_LSM_IOCTL_COMPAT_HEAD_PRESENT={compat}", output)
                self.assertIn(f"-DFT_LSM_IOCTL_COMPAT_UNION_PRESENT={compat}", output)
                # The audited fallback also needs the target's Module.symvers,
                # which this fixture does not have, so it stays disabled.
                self.assertIn("-DFT_GENL_HAS_FILTERED_MULTICAST=0", output)
                self.assertNotIn("-DFT_GENL_NO_MCAST_PERM", output)
        # Unknown probe output must never become verified member absence.
        unknown = self.make_contract(KERNELRELEASE="test", TEST_NATIVE=1)
        for name in ("FT_LSM_HAS_FILE_IOCTL_COMPAT", "FT_LSM_IOCTL_COMPAT_HEAD_PRESENT",
                     "FT_LSM_IOCTL_COMPAT_UNION_PRESENT"):
            self.assertIn("-D" + name + "=-1", unknown)

    def test_directory_topology_requires_every_hook(self):
        self.write_makefile()
        outside_kbuild = self.make_contract(TEST_NATIVE=1, TEST_COMPAT=1)
        self.assertNotIn("-D" + DIRECTORY_PROBE, outside_kbuild)
        for missing in ("", *TOPOLOGY_HOOKS):
            with self.subTest(missing=missing):
                output = self.make_contract(
                    KERNELRELEASE="fixture", TEST_NATIVE=1, TEST_COMPAT=1,
                    TEST_MISSING_HOOK=missing,
                )
                for hook in TOPOLOGY_HOOKS:
                    self.assertIn("->" + hook + ")", output)
                if missing:
                    self.assertNotIn("-D" + DIRECTORY_PROBE, output)
                else:
                    self.assertIn("-D" + DIRECTORY_PROBE + "=1", output)

    def test_production_and_bundled_probes_are_identical(self):
        production = KERNEL_SOURCE / "Makefile"
        if not production.is_file():
            self.skipTest("kernel source checkout unavailable; fixture generator tests remain independent")
        def snippet(text):
            start = text.index("ft_ioctl_probe =")
            marker = "ccflags-y += -DFT_GENL_HAS_FILTERED_MULTICAST="
            end = text.index("\n", text.index(marker, start)) + 1
            return text[start:end]
        actual = production.read_text(encoding="utf-8")
        expected = self.write_makefile()
        self.assertEqual(snippet(actual), snippet(expected))
        for macro in API_PROBES:
            self.assertIn("-D" + macro + "=", snippet(expected))
        for macro in (*PROBES, *GENL_PROBES, *AUDIT_PROBES):
            self.assertIn("-D" + macro + "=", snippet(expected))
        self.assertNotIn("FT_HAS_FILE_IOCTL_COMPAT", actual)

    def test_directory_and_raw_guard_bundle_and_external_names(self):
        lists = run_stage(
            'printf "%s\n" "${TRAMMEL_BUNDLE_SOURCES[@]}" --headers-- "${TRAMMEL_FLATTEN_HEADERS[@]}"'
        )
        source_list, header_list = lists.split("--headers--\n")
        sources, headers = source_list.splitlines(), header_list.splitlines()
        self.assertEqual(sources.count("directory.c"), 1)
        self.assertEqual(headers.count("directory.h"), 1)
        self.assertLess(headers.index("common.h"), headers.index("directory.h"))
        self.assertEqual(sources.count("raw_guard.c"), 1)
        self.assertEqual(headers.count("raw_guard.h"), 1)
        self.assertLess(headers.index("trammel_dev.h"), headers.index("raw_guard.h"))
        source, stage = self.work / "source", self.work / "stage"
        source.mkdir()
        stage.mkdir()
        for name in sources:
            (source / name).write_text("", encoding="utf-8")
        for name in headers:
            guard = "FIXTURE_" + name.replace(".", "_").upper()
            (source / name).write_text(f"#ifndef {guard}\n#define {guard}\n\n#endif\n", encoding="utf-8")
        config = "".join(
            f'#ifndef FT_{name}\n#define FT_{name} ""\n#endif\n' for name in OVERRIDES
        ) + "".join(f"#ifndef {name}\n#define {name} 0\n#endif\n" for name in (*PROBES, *API_PROBES, *GENL_PROBES, *AUDIT_PROBES, DIRECTORY_PROBE))
        (source / "config.h").write_text(
            "#ifndef FIXTURE_CONFIG_H\n#define FIXTURE_CONFIG_H\n" + config + "#endif\n", encoding="utf-8",
        )
        (source / "directory.h").write_text(
            '#ifndef FIXTURE_DIRECTORY_H\n#define FIXTURE_DIRECTORY_H\n#include "common.h"\nint directory_fixture(void);\n#endif\n', encoding="utf-8",
        )
        (source / "directory.c").write_text(
            '#include "directory.h"\nint directory_fixture(void) {\n#if FT_LSM_HAS_DIRECTORY_TOPOLOGY\nreturn 1;\n#else\nreturn 0;\n#endif\n}\n', encoding="utf-8",
        )
        (source / "raw_guard.h").write_text(
            '#ifndef FIXTURE_RAW_GUARD_H\n#define FIXTURE_RAW_GUARD_H\n#include "trammel_dev.h"\n'
            'int raw_guard_fixture(struct file *file, dev_t dev);\n#endif\n', encoding="utf-8",
        )
        body = '#include "raw_guard.h"\n'
        body += "".join(f"static const char *pin_{name.lower()} = FT_{name};\n" for name in OVERRIDES)
        for index, name in enumerate((*PROBES, *API_PROBES, *GENL_PROBES, *AUDIT_PROBES)):
            body += f"#if {name}\nstatic int feature_{index} = 1;\n#else\nstatic int feature_{index} = 0;\n#endif\n"
        body += "extern struct mapped_device *dm_get_md(dev_t dev);\n"
        body += "extern void dm_put(struct mapped_device *md);\n"
        body += "extern int deny_write_access(struct file *file);\n"
        body += "extern void allow_write_access(struct file *file);\n"
        body += "extern void fput(struct file *file);\n"
        body += "static noinline __cold int fixture_attributes(void) { return 0; }\n"
        body += "int raw_guard_fixture(struct file *file, dev_t dev) {\n"
        body += "struct mapped_device *md = dm_get_md(dev);\n"
        body += "dm_put(md); deny_write_access(file); allow_write_access(file); fput(file);\nreturn 0;\n}\n"
        (source / "raw_guard.c").write_text(body, encoding="utf-8")
        (source / "Makefile").write_text("# fixture production Makefile\n", encoding="utf-8")
        (source / "dkms.conf.in").write_text('PACKAGE_VERSION="@MODULE_VERSION@"\n', encoding="utf-8")
        dkms_script = b'#!/bin/sh\n# Fingerprints belong to target DKMS build time.\nexit 0\n'
        (source / "dkms-make.sh").write_bytes(dkms_script)
        (source / "ignored.mod.c").write_text("not a production source", encoding="utf-8")
        (source / "test").mkdir()
        (source / "test/ignored.c").write_text("not a production source", encoding="utf-8")
        mapping = self.work / "mapping.json"
        run_stage(
            'TRAMMEL_DIR="$1"\nDKMS_STAGE_SOURCE_DIR="$2"\nOBFUSCATION_MAP_PATH="$3"\n'
            'TRAMMEL_OBFUSCATE=1\ncopy_trammel_sources\nobfuscate_trammel_sources\nfinalize_bundled_trammel_layout',
            source, stage, mapping,
        )
        self.assertEqual([path.name for path in stage.glob("*.c")], ["trammel.c"])
        self.assertEqual(list(stage.glob("*.h")), [])
        self.assertFalse((stage / "test").exists())
        self.assertEqual((stage / "dkms-make.sh").read_bytes(), dkms_script)
        if os.name == "posix":
            self.assertEqual((stage / "dkms-make.sh").stat().st_mode & 0o777, 0o755)
        self.assertEqual((stage / "dkms.conf").read_text(), 'PACKAGE_VERSION="9.8.7"\n')
        bundled = (stage / "trammel.c").read_text(encoding="utf-8")
        payload = json.loads(mapping.read_text(encoding="utf-8"))
        self.assertIn("directory.c", payload["bundle_sources"])
        self.assertIn("directory.h", payload["flattened_headers"])
        self.assertIn("directory_fixture", payload["global"])
        self.assertIn("raw_guard.c", payload["bundle_sources"])
        self.assertIn("raw_guard.h", payload["flattened_headers"])
        self.assertIn("raw_guard_fixture", payload["global"])
        for name in (*["FT_" + key for key in OVERRIDES], *PROBES, *API_PROBES, *GENL_PROBES, *AUDIT_PROBES, DIRECTORY_PROBE):
            self.assertNotIn(name, payload["macro_mapping"])
            self.assertNotIn(name, payload["global"])
            self.assertRegex(bundled, rf"\b{re.escape(name)}\b")
        for name in KERNEL_APIS:
            self.assertNotIn(name, payload["global"])
            alias = payload["api_aliases"].get(name)
            if alias:
                self.assertIn(f"#define {alias} {name}\n", bundled)
            else:
                self.assertRegex(bundled, rf"\b{name}\s*\(")
        self.assertNotIn("noinline", payload["global"])
        self.assertNotIn("__cold", payload["global"])
        self.assertIn("noinline", bundled)
        self.assertIn("__cold", bundled)
        self.assertNotRegex(bundled, r'(?m)^\s*#include\s+"')

    def test_runtime_library_search_contract(self):
        staging = (ROOT / "tools/lib/pkg_stage.sh").read_text(encoding="utf-8")
        self.assertIn('env -u LD_LIBRARY_PATH ldd "${file}"', staging)
        self.assertIn('local cmd=("${PYTHON}" "${OBFUSCATE_SCRIPT}"', staging)
        self.assertIn('for pattern in "${VENDOR_RUNTIME_PATTERNS[@]}"', staging)
        rpm_builder = (ROOT / "tools/build_rpm.sh").read_text(encoding="utf-8")
        self.assertIn('for pattern in "${VENDOR_RUNTIME_PATTERNS[@]}"', rpm_builder)
        self.assertIn('audit_args+=(--dlopen-root "${APP_DIR}/lib/${path##*/}")', rpm_builder)
        for unit in ("dvagent.service", "dvweb.service"):
            self.assertIn("Environment=LD_LIBRARY_PATH=/opt/datasafebox-cmd-cli/lib",
                          (ROOT / "packaging" / unit).read_text(encoding="utf-8"))
        wrapper = self.work / "dv"
        run_stage('STAGED_WRAPPER_PATH="$1"\nwrite_cli_wrapper', wrapper)
        self.assertIn('export LD_LIBRARY_PATH="${APP_ROOT}/lib', wrapper.read_text(encoding="utf-8"))
        prefix = self.work / "grpc-prefix"
        (prefix / "lib").mkdir(parents=True)
        output = run_stage('GRPC_EL8_PREFIX="$1"\ninit_lib_search_dirs\nprintf "%s\\n" "${DSCC_LIB_SEARCH_DIRS[@]}"', prefix)
        self.assertIn(prefix.as_posix() + "/lib", output.splitlines())

    def test_build_passes_external_trammel_header_directory_to_cmake(self):
        mock_root = self.work / "cli source"
        mock_bin = self.work / "mock-bin"
        mock_root.mkdir()
        mock_bin.mkdir()
        trammel = self.work / "external-trammel"
        trammel.mkdir()
        (trammel / "trammel_genl.h").write_text("/* shared header fixture */\n", encoding="utf-8")
        capture = self.work / "cmake-arguments.txt"
        fake_cmake = mock_bin / "cmake"
        fake_cmake.write_text(
            '#!/usr/bin/env bash\n'
            'printf "%s\\n" "$*" >> "$CMAKE_CAPTURE"\n'
            'if [[ "$1" == "--build" ]]; then\n'
            '  mkdir -p "$MOCK_ROOT/bin"\n'
            '  : > "$MOCK_ROOT/bin/dv"\n'
            '  : > "$MOCK_ROOT/bin/dvagentd"\n'
            '  : > "$MOCK_ROOT/bin/dvwebd"\n'
            'fi\n',
            encoding="utf-8",
        )
        fake_cmake.chmod(0o755)
        script = (
            'ROOT_DIR="$1"\nTRAMMEL_DIR="$2"\nBUILD_DIR="$3"\n'
            'MOCK_BIN="$4"\nCMAKE_CAPTURE="$5"\nMOCK_ROOT="$ROOT_DIR"\n'
            'PATH="$MOCK_BIN:$PATH"\nexport CMAKE_CAPTURE MOCK_ROOT\n'
            'for prefix in PROD TEST; do\n'
            '  for key in "${PROFILE_KEYS[@]}"; do printf -v "${prefix}_${key}" "%s" ""; done\n'
            'done\nconfigure_and_build_cli\n'
        )
        run_stage(script, mock_root, trammel, self.work / "build", mock_bin, capture)
        configure_args = capture.read_text(encoding="utf-8").splitlines()[0]
        self.assertIn("-DTRAMMEL_INCLUDE_DIR=" + trammel.as_posix(), configure_args)
        self.assertIn(mock_root.as_posix(), configure_args)

    def test_rpm_audit_passes_only_vendor_elfs_as_dlopen_roots(self):
        compiler = shutil.which("cc")
        if not compiler:
            self.skipTest("host C compiler unavailable")

        root = self.work / "audit-root"
        libdir = root / "opt/datasafebox-cmd-cli/lib"
        libdir.mkdir(parents=True)
        for name in ("libycrypto_fixture.so.1", "libunrelated.so.1"):
            source = self.work / (name + ".c")
            source.write_text("int fixture(void) { return 0; }\n", encoding="utf-8")
            subprocess.run(
                [compiler, "-fPIC", "-shared", "-Wl,-soname," + name,
                 str(source), "-o", str(libdir / name)],
                check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            )

        capture_auditor = self.work / "capture_audit_args.py"
        capture_auditor.write_text(
            "import json, sys\nprint(json.dumps(sys.argv[1:]))\n", encoding="utf-8",
        )
        builder = (ROOT / "tools/build_rpm.sh").read_text(encoding="utf-8")
        function = re.search(r"(?ms)^audit_payload\(\) \{\n.*?^\}", builder)
        self.assertIsNotNone(function, "production audit_payload function missing")
        script = (
            'ROOT="$1"\nABI_AUDIT="$2"\nARCH=x64\n'
            + function.group(0)
            + '\naudit_payload "$ROOT"\n'
        )
        args = json.loads(run_stage(script, root, capture_auditor))
        dlopen_roots = [args[index + 1] for index, arg in enumerate(args[:-1])
                        if arg == "--dlopen-root"]
        self.assertEqual(dlopen_roots, ["/opt/datasafebox-cmd-cli/lib/libycrypto_fixture.so.1"])

    def test_flat_dscc_sdk_runtime_closure_and_vendor_libraries(self):
        compiler = shutil.which("cc")
        if not compiler:
            self.skipTest("host C compiler unavailable")

        sdk_root = self.work / "flat-sdk"
        libdir = sdk_root / "deps/lib"
        libdir.mkdir(parents=True)
        transitive_source = self.work / "transitive.c"
        transitive_source.write_text("int fixture_transitive(void) { return 41; }\n", encoding="utf-8")
        transitive_lib = libdir / "libfixture_transitive.so.1"
        subprocess.run(
            [compiler, "-fPIC", "-shared", "-Wl,-soname,libfixture_transitive.so.1",
             str(transitive_source), "-o", str(transitive_lib)],
            check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )

        core_source = self.work / "core.c"
        core_source.write_text(
            "extern int fixture_transitive(void);\n"
            "int fixture_core(void) { return fixture_transitive(); }\n", encoding="utf-8",
        )
        core_lib = libdir / "libdscc_fixture_core.so.1"
        subprocess.run(
            [compiler, "-fPIC", "-shared", "-Wl,-soname,libdscc_fixture_core.so.1",
             str(core_source), "-L", str(libdir), "-l:libfixture_transitive.so.1", "-o", str(core_lib)],
            check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )

        binary_source = self.work / "dv.c"
        binary_source.write_text(
            "extern int fixture_core(void);\n"
            "int main(void) { return fixture_core() != 41; }\n", encoding="utf-8",
        )
        binary = self.work / "dv"
        subprocess.run(
            [compiler, str(binary_source), "-L", str(libdir), "-Wl,--enable-new-dtags",
             "-Wl,-rpath," + str(libdir), "-l:libdscc_fixture_core.so.1", "-o", str(binary)],
            check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )

        vendor_libs = (
            "libycrypto_fixture.so.1", "libcrypto_stdeth.so.1", "libterminus.so.1",
            "libbinary_reader.so.1", "libsecp256k1.so.1",
        )
        for name in vendor_libs:
            (libdir / name).write_bytes(b"fixture runtime placeholder")

        stage_script = '''
DSCC_DIR="$1"
STAGE_DIR="$2"
STAGED_DV_PATH="${STAGE_DIR}${APP_DIR}/bin/dv"
mkdir -p "$(dirname "${STAGED_DV_PATH}")" "${STAGE_DIR}${APP_DIR}/lib"
install -m 0755 "$3" "${STAGED_DV_PATH}"
init_lib_search_dirs
stage_vendor_libs
stage_runtime_dependencies
'''
        stage = self.work / "stage"
        run_stage(stage_script, sdk_root, stage, binary)
        staged_libdir = stage / "opt/datasafebox-cmd-cli/lib"
        self.assertTrue((staged_libdir / core_lib.name).is_file())
        self.assertTrue((staged_libdir / transitive_lib.name).is_file())
        for name in vendor_libs:
            with self.subTest(vendor_library=name):
                self.assertTrue((staged_libdir / name).is_file())

        transitive_lib.unlink()
        failed_stage = self.work / "missing-transitive-stage"
        with self.assertRaises(subprocess.CalledProcessError) as failure:
            run_stage(stage_script, sdk_root, failed_stage, binary)
        self.assertIn("ERROR: unresolved runtime dependency: libfixture_transitive.so.1",
                      failure.exception.stderr)

    def test_grpc_source_lock_and_prefix_contract(self):
        lock = json.loads((ROOT / "tools/grpc_el8.lock.json").read_text(encoding="utf-8"))
        self.assertEqual(lock["commit"], "0879d3e2e96b5e51dac3c44ed05ddae7b172cd0f")
        self.assertEqual(lock["gitlinks"]["third_party/protobuf"], "24487dd1045c7f3d64a21f38a3f0c06cc4cf2edb")
        self.assertEqual(lock["protobuf_version"], "3.21.6")
        self.assertEqual(set(lock["gitlinks"]), {
            "third_party/abseil-cpp", "third_party/cares/cares", "third_party/protobuf",
            "third_party/re2", "third_party/zlib",
        })
        options = set(lock["cmake_options"])
        for option in ("-DBUILD_SHARED_LIBS=ON", "-DCMAKE_POSITION_INDEPENDENT_CODE=ON",
                       "-DgRPC_INSTALL=ON", "-DCMAKE_INSTALL_LIBDIR=lib",
                       "-Dprotobuf_BUILD_SHARED_LIBS=ON", "-DgRPC_SSL_PROVIDER=package"):
            self.assertIn(option, options)
        for provider in ("ABSL", "CARES", "PROTOBUF", "RE2", "ZLIB"):
            self.assertIn("-DgRPC_" + provider + "_PROVIDER=module", options)
        builder = (ROOT / "tools/build_grpc_el8.sh").read_text(encoding="utf-8")
        for export in ("PATH", "PKG_CONFIG_PATH", "CMAKE_PREFIX_PATH", "LD_LIBRARY_PATH"):
            self.assertIn("export " + export + "=", builder)
        self.assertIn('verify_prefix  # Cache hits', builder)
        self.assertIn('pkg_check_modules(PROTOBUF REQUIRED IMPORTED_TARGET protobuf)', builder)
        self.assertIn('find_program(GRPC_CPP_PLUGIN_EXECUTABLE grpc_cpp_plugin REQUIRED)', builder)
        self.assertIn("'ls-tree', 'HEAD', '--', name", builder)
        self.assertIn("line[0] != ' '", builder)

    def test_grpc_protobuf_pkg_config_version_gate(self):
        builder = (ROOT / "tools/build_grpc_el8.sh").read_text(encoding="utf-8")
        gate = re.search(
            r'(?m)^  case "\$\(pkg-config --modversion protobuf\)" in\n'
            r'(?:(?!^  esac$).*(?:\n|$))*^  esac$',
            builder,
        )
        self.assertIsNotNone(gate, "production protobuf pkg-config version gate missing")

        mock_bin = self.work / "mock-bin"
        mock_bin.mkdir()
        pkg_config = mock_bin / "pkg-config"
        pkg_config.write_text(
            '#!/bin/sh\nprintf \'%s\\n\' "$TEST_PROTOBUF_VERSION"\n',
            encoding="utf-8",
        )
        pkg_config.chmod(0o755)
        script = (
            'set -euo pipefail\n'
            'fail() { printf \'ERROR: %s\\n\' "$*" >&2; exit 1; }\n'
            + gate.group(0)
        )
        env = dict(os.environ, PATH=str(mock_bin) + os.pathsep + os.environ.get("PATH", ""))
        for version in ("3.21.6", "3.21.6.0"):
            with self.subTest(version=version):
                result = subprocess.run(
                    ["bash", "--noprofile", "--norc", "-c", script],
                    text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                    env=dict(env, TEST_PROTOBUF_VERSION=version),
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        for version in ("3.21.6.1", "3.21.7", "3.21.60", "3.21.6suffix", "", "malformed"):
            with self.subTest(version=version):
                result = subprocess.run(
                    ["bash", "--noprofile", "--norc", "-c", script],
                    text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                    env=dict(env, TEST_PROTOBUF_VERSION=version),
                )
                self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn("wrong protobuf pkg-config version", result.stderr)

    def test_grpc_source_fetch_is_shallow_and_identity_remains_pinned(self):
        builder = (ROOT / "tools/build_grpc_el8.sh").read_text(encoding="utf-8")
        self.assertIn(
            'git clone --depth 1 --single-branch --no-checkout --branch "${SOURCE[1]}"',
            builder,
        )
        self.assertIn('checkout --detach "${SOURCE[2]}"', builder)
        self.assertIn(
            'submodule update --init --recursive --depth 1 -- "${MODULES[@]}"',
            builder,
        )
        self.assertIn("git(source, 'rev-parse', 'HEAD') != lock['commit']", builder)
        self.assertIn("git(source, 'ls-tree', 'HEAD', '--', name)", builder)
        self.assertIn("record[:3] != ['160000', 'commit', expected]", builder)
        self.assertIn(
            "git(child, 'rev-parse', 'HEAD') != expected or git(child, 'status', '--porcelain')",
            builder,
        )
        self.assertIn("line[0] != ' '", builder)

    def test_rpm_workflow_and_manual_requires_contract(self):
        import yaml
        workflow = yaml.safe_load((ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8"))
        deb, rpm = workflow["jobs"]["build-linux"], workflow["jobs"]["build-linux-rpm"]
        self.assertEqual(deb["container"]["image"], "ubuntu:20.04")
        deb_steps = "\n".join(step.get("run", "") for step in deb["steps"])
        self.assertIn('asset="dscc-sdk-linux-${ARCH}.zip"', deb_steps)
        self.assertNotIn("build_grpc_el8.sh", deb_steps)
        self.assertIn("ctest --test-dir build --output-on-failure", deb_steps)
        self.assertEqual(rpm["container"]["image"], "almalinux:8.10")
        self.assertEqual(rpm["env"]["PYTHON"], "/usr/bin/python3.9")
        rpm_steps = "\n".join(step.get("run", "") for step in rpm["steps"])
        self.assertIn("'PyYAML==6.0.2'", rpm_steps)
        self.assertIn("--ignore-installed --prefix=/usr", rpm_steps)
        self.assertIn('"${PYTHON}" -I -c \'import yaml\'', rpm_steps)
        self.assertIn("'cmake==3.28.4'", rpm_steps)
        self.assertIn('asset="dscc-sdk-linux-el8-${ARCH}.zip"', rpm_steps)
        self.assertNotIn('asset="dscc-sdk-linux-${ARCH}.zip"', rpm_steps)
        self.assertNotRegex(rpm_steps, r"\b(?:protobuf-devel|grpc-devel|grpc-plugins)\b")
        self.assertIn('source "${GRPC_EL8_CACHE_DIR}/env.sh"', rpm_steps)
        self.assertNotIn("ctest --test-dir build", rpm_steps)
        self.assertFalse(any(step.get("name") == "Run tests" for step in rpm["steps"]))
        self.assertIn("--verify-rpm-requires rpm-requires.txt", rpm_steps)
        for binary in ("dv", "dvagentd", "dvwebd"):
            self.assertIn("--require-binary /opt/datasafebox-cmd-cli/bin/" + binary, rpm_steps)
        publication = "\n".join(step.get("run", "") for step in workflow["jobs"]["publish-rpm"]["steps"])
        self.assertIn("sha256sum -c SHA256SUMS-rpm-*", publication)
        self.assertEqual(publication.count("for el in 8 9; do"), 2)
        self.assertIn('cp "${rpm}" "${target}${base}"', publication)
        spec = (ROOT / "tools/build_rpm.sh").read_text(encoding="utf-8")
        self.assertIn("Release: ${RPM_RELEASE}.el8", spec)
        self.assertIn("AutoReqProv: no", spec)
        self.assertIn("$(sed 's/^/Requires: /'", spec)
        self.assertIn('--verify-rpm-requires "${actual_requires}"', spec)
        self.assertIn('"${CXX:-g++}" -dumpfullversion -dumpversion', spec)
        self.assertIn('"${CC:-gcc}" -dumpmachine', spec)
        self.assertIn('"${CXX:-g++}" -dumpmachine', spec)

    def test_rpm_uses_isolated_fresh_build_cache(self):
        spec = (ROOT / "tools/build_rpm.sh").read_text(encoding="utf-8")
        self.assertIn('mktemp -d "${TMPDIR:-/tmp}/datasafebox-rpm-build.XXXXXX"', spec)
        self.assertIn('BUILD_DIR="${RPM_BUILD_DIR}"', spec)
        self.assertIn("cleanup_rpm_build_dir", spec)
        self.assertLess(
            spec.index('RPM_BUILD_DIR="$(mktemp -d "${TMPDIR:-/tmp}/datasafebox-rpm-build.XXXXXX")"'),
            spec.index("configure_and_build_cli\n"),
        )

    def test_rpm_ctest_gate_runs_before_packaging_and_rejects_empty_or_failed_builds(self):
        spec = (ROOT / "tools/build_rpm.sh").read_text(encoding="utf-8")
        ctest_command = 'ctest --test-dir "${BUILD_DIR}" --output-on-failure --no-tests=error'
        self.assertEqual(spec.count(ctest_command), 1)
        self.assertLess(spec.index("configure_and_build_cli\n"), spec.index(ctest_command))
        self.assertLess(spec.index(ctest_command), spec.index("split_debug_symbols\n"))

        cmake = shutil.which("cmake")
        ctest = shutil.which("ctest")
        if not cmake or not ctest:
            self.skipTest("CMake/CTest unavailable for the RPM CTest gate fixture")

        def configure_fixture(name, test_definition):
            source = self.work / (name + "-source")
            source.mkdir()
            (source / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.16)\n"
                f"project({name} NONE)\n"
                "enable_testing()\n" + test_definition,
                encoding="utf-8",
            )
            build = self.work / (name + "-build")
            subprocess.run(
                [cmake, "-S", str(source), "-B", str(build)],
                check=True, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            )
            return build

        def run_ctest(build):
            return subprocess.run(
                [ctest, "--test-dir", str(build), "--output-on-failure", "--no-tests=error"],
                text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            )

        passing_build = configure_fixture(
            "rpm_ctest_passing",
            'add_test(NAME passing COMMAND "${CMAKE_COMMAND}" -E true)\n',
        )
        self.assertEqual(run_ctest(passing_build).returncode, 0)

        empty_build = configure_fixture("rpm_ctest_empty", "")
        self.assertNotEqual(run_ctest(empty_build).returncode, 0)

        failing_build = configure_fixture(
            "rpm_ctest_failing",
            'add_test(NAME deliberate_failure COMMAND "${CMAKE_COMMAND}" -E false)\n',
        )
        failure = run_ctest(failing_build)
        self.assertNotEqual(failure.returncode, 0)
        self.assertIn("deliberate_failure", failure.stdout + failure.stderr)

    def test_directory_obfuscation_compiles_with_and_without_topology(self):
        source = self.work / "source"
        source.mkdir()
        includes = self.work / "include"
        includes.mkdir()
        (includes / "fixture_kernel.h").write_text('''#include <stddef.h>
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
struct kprobe { int addr; };
struct kretprobe { struct kprobe kp; };
''', encoding="utf-8")
        (includes / "fixture_mount.h").write_text('''#define MS_BIND 3
''', encoding="utf-8")
        (source / "config.h").write_text('''#ifndef FIXTURE_CONFIG_H
#define FIXTURE_CONFIG_H
#ifndef FT_LSM_HAS_DIRECTORY_TOPOLOGY
#define FT_LSM_HAS_DIRECTORY_TOPOLOGY 0
#endif
#endif
''', encoding="utf-8")
        (source / "directory.h").write_text('''#ifndef FIXTURE_DIRECTORY_H
#define FIXTURE_DIRECTORY_H
#include "config.h"
#include <fixture_kernel.h>
struct directory_request { unsigned path_len; unsigned flags; char path[4]; };
int directory_fixture(void);
int setup_fixture(void);
#endif
''', encoding="utf-8")
        (source / "setup.c").write_text('''#include "directory.h"
static struct kprobe kp = { .addr = 1 };
int setup_fixture(void) { return kp.addr; }
''', encoding="utf-8")
        (source / "directory.c").write_text('''#include "directory.h"
_Static_assert(offsetof(struct directory_request, path_len) == 0, "layout");
_Static_assert(offsetof(struct directory_request, flags) == 4, "layout");
_Static_assert(offsetof(struct directory_request, path) == 8, "layout");
#if FT_LSM_HAS_DIRECTORY_TOPOLOGY
#include <fixture_mount.h>
static const char *const directory_completion_symbols[][2] = { { "a" }, { "b" } };
static struct kretprobe directory_completion_probes[ARRAY_SIZE(directory_completion_symbols)];
#endif
int directory_fixture(void) {
#if FT_LSM_HAS_DIRECTORY_TOPOLOGY
    struct kretprobe *probe = &directory_completion_probes[0];
    probe->kp.addr = MS_BIND;
    return probe->kp.addr + ARRAY_SIZE(directory_completion_symbols);
#else
    return 0;
#endif
}
''', encoding="utf-8")
        mapping = self.work / "mapping.json"
        subprocess.run(
            [sys.executable, "-I", str(ROOT / "tools/obfuscate_trammel.py"),
             "--src-dir", str(source), "--map-path", str(mapping)],
            check=True, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        payload = json.loads(mapping.read_text(encoding="utf-8"))
        self.assertNotIn("ARRAY_SIZE", payload["global"])
        self.assertNotIn(DIRECTORY_PROBE, payload["macro_mapping"])
        self.assertIn("kp", payload["global"])
        compiler = shutil.which("cc")
        if not compiler:
            self.skipTest("host C compiler unavailable")
        for enabled in (None, 0, 1):
            with self.subTest(topology=enabled):
                entry = self.work / "main.c"
                entry.write_text(
                    "int " + payload["global"]["setup_fixture"] + "(void);"
                    "int " + payload["global"]["directory_fixture"] + "(void);"
                    "int main(void) { return " + payload["global"]["setup_fixture"] + "() != 1 || "
                    + payload["global"]["directory_fixture"] + "() != " + str(5 if enabled else 0) + "; }",
                    encoding="utf-8",
                )
                binary = self.work / "check"
                result = subprocess.run(
                    [compiler, "-std=c11", "-Wall", "-Werror", "-Wundef", "-I", str(includes),
                     *([] if enabled is None else ["-D" + DIRECTORY_PROBE + "=" + str(enabled)]),
                     str(source / "trammel.c"),
                     str(entry), "-o", str(binary)],
                    text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
