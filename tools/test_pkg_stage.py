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
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
OVERRIDES = {
    "DVAGENT_HASH_OVERRIDE": "a" * 64,
    "DVAGENT_PATH_OVERRIDE": "/approved/dvagentd",
    "MKFS_EXT4_HASH_OVERRIDE": "b" * 64,
    "MKFS_EXT4_PATH_OVERRIDE": "/usr/sbin/mke2fs",
    "BLKID_HASH_OVERRIDE": "c" * 64,
    "BLKID_PATH_OVERRIDE": "/usr/sbin/blkid",
}
PROBES = ("FT_LSM_HAS_FILE_IOCTL", "FT_LSM_HAS_FILE_IOCTL_COMPAT")
DIRECTORY_PROBE = "FT_LSM_HAS_DIRECTORY_TOPOLOGY"
TOPOLOGY_HOOKS = ("sb_mount", "sb_umount", "sb_pivotroot", "move_mount")
KERNEL_APIS = ("dm_get_md", "dm_put", "deny_write_access", "allow_write_access", "fput")


def run_stage(script, *args):
    return subprocess.run(
        ["bash", "--noprofile", "--norc", "-c",
         'set -euo pipefail\nROOT_DIR="$1"\nVERSION=9.8.7\n'
         'source "${ROOT_DIR}/tools/lib/pkg_stage.sh"\nshift\n' + script,
         "pkg-stage-test", str(ROOT), *map(str, args)],
        check=True, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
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
        header = "struct security_hook_heads {\n"
        header += "".join(f"    int {hook};\n" for hook in head_fields)
        header += "};\nunion security_list_options {\n"
        header += "".join(f"    int {hook};\n" for hook in union_fields)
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
        raw_guard = ROOT / "trammel_lkm/raw_guard.c"
        if not raw_guard.is_file():
            self.skipTest("kernel source checkout unavailable")
        source = raw_guard.read_text(encoding="utf-8")
        self.assertIn("!FT_LSM_HAS_FILE_IOCTL", source)
        self.assertIn("IS_ENABLED(CONFIG_COMPAT) && !FT_LSM_HAS_FILE_IOCTL_COMPAT", source)
        self.assertIn("!IS_ENABLED(CONFIG_BLK_DEV_DM)", source)
        self.assertIn("return -EOPNOTSUPP;", source)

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
        for makefile in (ROOT / "trammel_lkm/Makefile", self.work / "Makefile"):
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

    def test_ioctl_header_facts_and_existing_genetlink_probe(self):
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
        headers = self.work / "headers/include/net"
        headers.mkdir(parents=True)
        for safe in ("#define GENL_MCAST_CAP_SYS_ADMIN 1", "unsigned cap_sys_admin:1;"):
            (headers / "genetlink.h").write_text(safe, encoding="utf-8")
            for native, compat in ((1, 1), (1, 0), (0, 1), (0, 0)):
                with self.subTest(header=safe, native=native, compat=compat):
                    output = self.make_contract(
                        KERNELRELEASE="5.4.0-backported", srctree=self.work / "headers",
                        TEST_NATIVE=native, TEST_COMPAT=compat,
                    )
                    self.assertIn(f"-D{PROBES[0]}={native}", output)
                    self.assertIn(f"-D{PROBES[1]}={compat}", output)
                    self.assertIn("->file_ioctl)", output)
                    self.assertIn("->file_ioctl_compat)", output)
                    self.assertNotIn("-DFT_GENL_NO_MCAST_PERM", output)
        (headers / "genetlink.h").write_text("struct genl_multicast_group { char name[16]; };", encoding="utf-8")
        output = self.make_contract(KERNELRELEASE="test", srctree=self.work / "headers", TEST_NATIVE=1, TEST_COMPAT=0)
        self.assertIn("-DFT_GENL_NO_MCAST_PERM", output)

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
        production = ROOT / "trammel_lkm/Makefile"
        if not production.is_file():
            self.skipTest("kernel source checkout unavailable; fixture generator tests remain independent")
        prefixes = ("ft_ioctl_probe =", "ccflags-y += -DFT_LSM_HAS_FILE_IOCTL",
                    "ft_directory_hooks :=", "ccflags-y += -D" + DIRECTORY_PROBE)
        def snippet(text):
            return [line for line in text.splitlines() if line.startswith(prefixes)]
        actual = production.read_text(encoding="utf-8")
        expected = self.write_makefile()
        self.assertEqual(len(snippet(actual)), 5)
        self.assertEqual(snippet(actual), snippet(expected))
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
        ) + "".join(f"#ifndef {name}\n#define {name} 0\n#endif\n" for name in (*PROBES, DIRECTORY_PROBE))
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
        for index, name in enumerate((*PROBES, "FT_GENL_NO_MCAST_PERM")):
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
        for name in (*["FT_" + key for key in OVERRIDES], *PROBES, DIRECTORY_PROBE, "FT_GENL_NO_MCAST_PERM"):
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

    def test_directory_obfuscation_compiles_with_and_without_topology(self):
        compiler = shutil.which("cc")
        if not compiler:
            self.skipTest("host C compiler unavailable")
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
            ["python3", "-I", str(ROOT / "tools/obfuscate_trammel.py"),
             "--src-dir", str(source), "--map-path", str(mapping)],
            check=True, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        payload = json.loads(mapping.read_text(encoding="utf-8"))
        self.assertNotIn("ARRAY_SIZE", payload["global"])
        self.assertNotIn(DIRECTORY_PROBE, payload["macro_mapping"])
        self.assertIn("kp", payload["global"])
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
