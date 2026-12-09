#!/usr/bin/env python3
"""Disposable packaging fixtures using a host C compiler, not real kernel builds.

No real DKMS, installed files, devices or services are touched. Lifecycle
fixtures run production-generated scripts using private, stateful command fakes.

Run: python3 -I tools/test_pkg_stage.py
"""
import gzip
import hashlib
import json
import lzma
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
KERNEL_SOURCE = Path(os.environ.get("TRAMMEL_TEST_SOURCE_DIR", ROOT / "trammel_lkm"))
NFS_PROBES = (
    "FT_LSM_HAS_NFS_MOUNT_OPTS", "FT_NFS_MOUNT_API",
    "FT_NFS_FTRACE_REGS", "FT_NFS_FTRACE_PTREGS",
)
API_PROBES = (
    "FT_LSM_HAS_HLIST", "FT_LSM_FILE_OPEN_HAS_CRED", "FT_TASK_KILL_USES_KERNEL_SIGINFO",
    "FT_TASK_WORK_HAS_NOTIFY_MODE", "FT_VMA_HAS_ITERATOR",
    "FT_D_REAL_TAKES_INODE", "FT_D_REAL_TAKES_TYPE", "FT_NSPROXY_COUNT_IS_REFCOUNT",
    "FT_LSM_XATTR_HAS_IDMAP", "FT_LSM_XATTR_HAS_USERNS",
    "FT_LSM_SETATTR_HAS_IDMAP", "FT_HAS_ACL_HOOKS",
    "FT_LSM_KEY_PERM_USES_ENUM", "FT_LSM_HAS_SCTP_BIND_CONNECT",
    "FT_LSM_HAS_BPF_HOOKS", "FT_LSM_HAS_PERF_EVENT_HOOKS",
    "FT_LSM_HAS_FS_CONTEXT_PARSE_PARAM", "FT_LSM_HAS_URING_HOOKS",
    "FT_LSM_HAS_URING_CMD", "FT_LSM_HAS_MOVE_MOUNT", "FT_HAS_UAPI_MOUNT",
    *NFS_PROBES,
)
BUILD_OPTION_PROBES = ("FT_REQUIRE_FULL_COMPAT", "FT_REQUIRE_PIPE_GUARD")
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
    "FT_GENL_AUDITED_RECEIVER_LIFETIME", "FT_GENL_HAS_FILTERED_MULTICAST",
)
AUDIT_PROBES = (
    "FT_IOCTL_AUDITED_SHARED_DISPATCH", "FT_IOCTL_AUDITED_X32",
    "FT_LSM_IOCTL_COMPAT_HEAD_PRESENT", "FT_LSM_IOCTL_COMPAT_UNION_PRESENT",
)
DIRECTORY_PROBE = "FT_LSM_HAS_DIRECTORY_TOPOLOGY"
TOPOLOGY_HOOKS = ("sb_mount", "sb_umount", "sb_pivotroot", "move_mount")
NFS_HOOKS = ("sb_set_mnt_opts", "sb_clone_mnt_opts")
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
        env=dict(os.environ, PYTHON=Path(sys.executable).as_posix()), timeout=120,
    ).stdout


class _LifecycleSandbox:
    # Execute production-generated scripts, never a reimplementation of them.
    version = "9.8.7"  # run_stage's explicit fixture VERSION, not the release version.
    kernel = "fixture-current"

    def __init__(self, root, web=True):
        self.root = root.resolve()
        self.root.mkdir(parents=True)
        self.bin = self.root / "fake-bin"
        self.bin.mkdir()
        self.events_path = self.root / "events.jsonl"
        self.state_path = self.root / "state.json"
        self.app = self.root / "opt/datasafebox-cmd-cli"
        self.helper_dir = self.root / "usr/lib/datasafebox-cmd-cli"
        self.source = self.root / ("usr/src/trammel-" + self.version)
        self.generated = self.root / "generated"
        self.helper = self.helper_dir / "manage.sh"
        for directory in (self.app / "bin", self.helper_dir, self.source,
                          self.generated, self.root / "run", self.root / "dev",
                          self.root / "tmp", self.root / "stage/DEBIAN",
                          self.root / "lib/modules" / self.kernel / "build"):
            directory.mkdir(parents=True, exist_ok=True)
        if web:
            binary = self.app / "bin/dvwebd"
            binary.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
            binary.chmod(0o755)
        self.update(records=[], query_rc=0, fail={}, loaded=False, modules={}, guard_errors=[],
                    module_path=None, layout="extra", disk_fault=None,
                    no_device=False, group=False, user=False)
        self._write_fakes()
        self.env = {
            "PATH": self.bin.as_posix(), "HOME": self.root.as_posix(),
            "TMPDIR": (self.root / "tmp").as_posix(), "LANG": "C", "LC_ALL": "C",
            "FIXTURE_ROOT": self.root.as_posix(), "PYTHONNOUSERSITE": "1",
        }
        run_stage(
            'HELPER_STAGE_DIR="$1"\nDKMS_SOURCE_DIR="$2"\n'
            'MANAGE_HEADERS_HINT="fixture headers"\nMANAGE_RETRY_HINT="fixture retry"\n'
            'write_manage_script\n', self.generated, self.source,
        )
        original = self.generated / "manage.sh"
        original.write_text(self._sandbox_paths(original.read_text(encoding="utf-8")),
                            encoding="utf-8")
        self._check_script(original)
        self.helper.write_text(
            '#!/bin/sh\nprintf \'["helper", "%s"]\\n\' "$1" >> "$FIXTURE_ROOT/events.jsonl"\n'
            'exec /bin/sh "' + original.as_posix() + '" "$@"\n', encoding="utf-8",
        )
        self.helper.chmod(0o755)

    def update(self, **changes):
        state = json.loads(self.state_path.read_text(encoding="utf-8")) if self.state_path.exists() else {}
        state.update(changes)
        self.state_path.write_text(json.dumps(state), encoding="utf-8")

    def seed_module(self, layout="extra", suffix="", link=False, broken=False,
                    name="trammel", kernel=None, owner=version, metadata=True):
        """Materialize a fake module; its name/vermagic live in the file, not flags.

        These are explicitly not ELF modules. gzip/xz use real compression;
        symlinks use the real private filesystem. The ownership ledger models
        removal of one configured DKMS version, not DKMS transaction rollback.
        """
        kernel = self.kernel if kernel is None else kernel
        path = self.root / "lib/modules" / self.kernel / layout / ("trammel.ko" + suffix)
        target = (self.root / "lib/modules" / self.kernel / "fixture-target" / path.name
                  if link else path)
        target.parent.mkdir(parents=True, exist_ok=True)
        path.parent.mkdir(parents=True, exist_ok=True)
        payload = (b"FIXTURE MODULE\n" + json.dumps({
            "name": name, "vermagic": kernel + " SMP mod_unload",
        }).encode("utf-8") if metadata else b"FIXTURE MODULE WITHOUT METADATA\n")
        if suffix == ".gz":
            payload = gzip.compress(payload, mtime=0)
        elif suffix == ".xz":
            payload = lzma.compress(payload)
        elif suffix:
            raise ValueError("unsupported fixture compression: " + suffix)
        if not broken:
            target.write_bytes(payload)
        if link:
            path.symlink_to(target)
        elif broken:
            raise ValueError("broken fixture requires a symlink")
        state = json.loads(self.state_path.read_text(encoding="utf-8"))
        state["module_path"] = path.as_posix()
        state["modules"][target.as_posix()] = {
            "dkms_version": owner, "sha256": hashlib.sha256(payload).hexdigest(),
        }
        self.update(**state)
        return path

    def seed_other_kernels(self):
        records = []
        for kernel in ("fixture-other", "fixture-newer"):
            directory = self.root / "lib/modules" / kernel
            (directory / "kernel").mkdir(parents=True)
            (directory / "build").mkdir()
            records.append("trammel/" + self.version + ", " + kernel + ", x86_64: installed")
        self.update(records=records,
                    fail={"dkms build fixture-other": 26, "dkms install fixture-newer": 27})

    def events(self):
        if not self.events_path.exists():
            return []
        return [json.loads(line) for line in self.events_path.read_text(encoding="utf-8").splitlines()]

    def calls(self, command, action=None):
        return [event for event in self.events()
                if event[0] == command and (action is None or event[1:2] == [action])]

    def _sandbox_paths(self, script):
        # These are the only production constants changed in the TEST COPY.
        for prefix in ("/etc/modules-load.d", "/lib/modules", "/run/reboot-required",
                       "/var/lib/dkms", "/var/lib/dvweb", "/usr/src",
                       "/dev/${MODULE_NAME}"):
            script = re.sub(r"(?<![\w./-])" + re.escape(prefix),
                            lambda match: self.root.as_posix() + match.group(0), script)
        return script

    @staticmethod
    def _check_script(script):
        content = script.read_text(encoding="utf-8")
        # Fail closed if a new production side-effect path has not been mapped.
        forbidden = r'(?<![\w./-])/(?:etc/|run/|lib/modules|usr/src|var/lib/|dev/(?!null\b))'
        if re.search(forbidden, content):
            raise AssertionError("unsandboxed production path in " + str(script))
        if re.search(r'(?m)^\s*/(?:usr/)?s?bin/(?!sh\b)', content):
            raise AssertionError("absolute external command bypasses fixture PATH")

    def run(self, script, *args):
        self._check_script(script)
        result = subprocess.run(
            ["/bin/sh", str(script), *map(str, args)], cwd=self.root,
            env=self.env, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            timeout=15,
        )
        # Scriptlets deliberately redirect/ignore some command failures. A guard
        # violation must still fail the test, even when its stderr was hidden.
        guards = json.loads(self.state_path.read_text(encoding="utf-8"))["guard_errors"]
        if guards:
            result.stderr += "\nFIXTURE GUARD: " + repr(guards)
        return result

    def manage(self, action="install"):
        return self.run(self.helper, action)

    @staticmethod
    def _production_function(filename, name, following):
        source = (ROOT / "tools" / filename).read_text(encoding="utf-8")
        start = re.search(r"(?m)^" + re.escape(name) + r"\(\) \{\s*$", source)
        if start is None:
            raise AssertionError("missing production function " + name)
        end = re.search(r"(?m)^" + re.escape(following) + r"\(\) \{\s*$", source[start.end():])
        if end is None:
            raise AssertionError("missing production boundary " + following)
        # A non-greedy ^} match would stop at shell functions inside the spec heredoc.
        return source[start.start():start.end() + end.start()]

    def rpm_scripts(self):
        function = self._production_function("build_rpm.sh", "write_spec", "build_package")
        spec = self.root / "fixture.spec"
        requires = self.root / "requires.txt"
        requires.write_text("glibc >= 2.28\n", encoding="utf-8")
        run_stage(
            'APP_DIR="$1"\nHELPER_DIR="$2"\nDKMS_SOURCE_DIR="$3"\n'
            'STAGE_DIR="$4"\nRPM_REQUIRES_FILE="$5"\n'
            'ARCH=x86_64\nRPM_RELEASE=2\nSYSTEMD_UNIT_DIR=/usr/lib/systemd/system\n'
            'DVWEBD_BIN_SOURCE=fixture-web\n' + function + '\nwrite_spec "$6"\n',
            self.app, self.helper_dir, self.source, self.root / "stage", requires, spec,
        )
        sections = {}
        spec_text = spec.read_text(encoding="utf-8")
        for section in ("post", "posttrans", "preun", "postun"):
            match = re.search(r"(?ms)^%" + section + r"\s*\n(.*?)(?=^%[a-z]|\Z)", spec_text)
            if match is None:
                raise AssertionError("missing generated RPM section " + section)
            script = self.root / ("rpm-" + section + ".sh")
            script.write_text(self._sandbox_paths(match.group(1)), encoding="utf-8")
            sections[section] = script
        return sections

    def deb_scripts(self):
        functions = "\n".join(
            self._production_function("build_deb.sh", name, following)
            for name, following in (("write_postinst", "write_prerm"),
                                    ("write_prerm", "write_postrm"),
                                    ("write_postrm", "write_maintainer_files"))
        )
        run_stage('APP_DIR="$1"\nHELPER_DIR="$2"\nSTAGE_DIR="$3"\n'
                  + functions + '\nwrite_postinst\nwrite_prerm\nwrite_postrm\n',
                  self.app, self.helper_dir, self.root / "stage")
        scripts = {}
        for name in ("postinst", "prerm", "postrm"):
            script = self.root / "stage/DEBIAN" / name
            script.write_text(self._sandbox_paths(script.read_text(encoding="utf-8")), encoding="utf-8")
            scripts[name] = script
        return scripts

    def deb_postinst(self):
        return self.deb_scripts()["postinst"]

    def _write_fakes(self):
        dispatcher = self.bin / "fixture-command"
        dispatcher.write_text("#!" + sys.executable + " -I\n" + r'''
import gzip
import hashlib
import json
import lzma
import os
from pathlib import Path
import re
import subprocess
import sys

root = Path(os.environ['FIXTURE_ROOT']).resolve()
state_path = root / 'state.json'
state = json.loads(state_path.read_text(encoding='utf-8'))
command, args = Path(sys.argv[0]).name, sys.argv[1:]
with (root / 'events.jsonl').open('a', encoding='utf-8') as events:
    events.write(json.dumps([command, *args]) + '\n')


def private(value, follow=True):
    lexical = Path(os.path.abspath(value))
    path = lexical.resolve()
    for candidate in (lexical, path):
        if candidate != root and root not in candidate.parents:
            raise ValueError('refusing non-private path: ' + value)
    return path if follow else lexical


def module_metadata(value):
    if not value:
        return None
    path = private(value)
    if not path.is_file():
        return None
    payload = path.read_bytes()
    try:
        if path.suffix == '.gz':
            payload = gzip.decompress(payload)
        elif path.suffix == '.xz':
            payload = lzma.decompress(payload)
        if not payload.startswith(b'FIXTURE MODULE\n'):
            return None
        metadata = json.loads(payload.split(b'\n', 1)[1])
    except (ValueError, OSError, EOFError, lzma.LZMAError):
        return None
    return metadata if isinstance(metadata, dict) else None


def usable_module():
    metadata = module_metadata(state['module_path'])
    return bool(metadata and metadata.get('name') == 'trammel'
                and metadata.get('vermagic', '').split()[:1] == ['fixture-current'])


def install_module(kernel):
    # Fake bytes cannot be loaded by the host. Metadata must survive on disk.
    path = private(str(root / 'lib/modules' / kernel / state['layout'] / 'trammel.ko'))
    path.parent.mkdir(parents=True, exist_ok=True)
    state['module_path'] = str(path)
    fault = state['disk_fault']
    if fault == 'missing_file':
        return
    if fault == 'broken_link':
        target = private(str(root / 'lib/modules' / kernel / 'missing-target.ko'))
        if path.exists() or path.is_symlink():
            path.unlink()
        path.symlink_to(target)
        return
    metadata = {
        'name': 'other_module' if fault == 'wrong_name' else 'trammel',
        'vermagic': ('fixture-current-other' if fault == 'wrong_kernel' else kernel) + ' SMP mod_unload',
    }
    payload = (b'FIXTURE MODULE WITHOUT METADATA\n' if fault == 'missing_metadata'
               else b'FIXTURE MODULE\n' + json.dumps(metadata).encode('utf-8'))
    path.write_bytes(payload)
    state['modules'][str(path)] = {
        'dkms_version': '9.8.7', 'sha256': hashlib.sha256(payload).hexdigest(),
    }


def option(name):
    return args[args.index(name) + 1] if name in args else None


def matching(record):
    return re.match(r'^trammel(?:/9\.8\.7(?=[:,\s])|,\s*9\.8\.7(?=[:,\s]))', record)


def perform():
    if command == 'uname':
        print('fixture-current' if args == ['-r'] else 'x86_64')
    elif command == 'lsmod':
        print('Module Size Used by')
        if state['loaded']:
            print('trammel 16384 1')
    elif command == 'dkms':
        action = args[0]
        if option('-m') != 'trammel' or option('-v') != '9.8.7':
            raise ValueError('unexpected DKMS module/version: ' + repr(args))
        if action == 'status':
            print('\n'.join(state['records']), end='\n' if state['records'] else '')
            return state['query_rc']
        key = 'dkms ' + action
        code = state['fail'].get(key + ' ' + str(option('-k')), state['fail'].get(key, 0))
        if code:
            return code
        registered = any(matching(record) for record in state['records'])
        if action == 'add':
            if registered:
                print('DKMS tree already contains: trammel-9.8.7', file=sys.stderr)
                return 3
            state['records'].append('trammel/9.8.7: added')
        elif action in ('build', 'install'):
            if not registered:
                return 4
            state['records'] = [
                record for record in state['records']
                if not (matching(record) and (': added' in record or ', ' + str(option('-k')) + ',' in record))
            ]
            state['records'].append('trammel/9.8.7, ' + str(option('-k'))
                                    + ', x86_64: ' + ('built' if action == 'build' else 'installed'))
            if action == 'install':
                install_module(option('-k'))
        elif action == 'remove':
            if '--all' not in args:
                raise ValueError('fixture only permits version-scoped DKMS remove --all')
            state['records'] = [record for record in state['records'] if not matching(record)]
            for value, owner in list(state['modules'].items()):
                path = private(value)
                if (owner['dkms_version'] == option('-v') and path.is_file()
                        and hashlib.sha256(path.read_bytes()).hexdigest() == owner['sha256']):
                    path.unlink()
                    del state['modules'][value]
        else:
            raise ValueError('unexpected DKMS action: ' + action)
    elif command == 'modinfo':
        if state['fail'].get('modinfo'):
            return state['fail']['modinfo']
        field, kernel, filename, operands = None, None, False, []
        index = 0
        while index < len(args):
            arg = args[index]
            if arg in ('-k', '-F'):
                if index + 1 == len(args):
                    raise ValueError('missing modinfo option argument')
                if arg == '-k':
                    kernel = args[index + 1]
                else:
                    field = args[index + 1]
                index += 2
            elif arg == '-n':
                filename = True
                index += 1
            elif arg.startswith('-'):
                raise ValueError('unapproved modinfo option: ' + arg)
            else:
                operands.append(arg)
                index += 1
        if len(operands) != 1:
            raise ValueError('unexpected modinfo operands: ' + repr(args))
        if filename:
            if field or operands != ['trammel'] or kernel != 'fixture-current':
                raise ValueError('unexpected module path query: ' + repr(args))
            if not module_metadata(state['module_path']):
                return 1
            print(state['module_path'])
        else:
            if field not in ('name', 'vermagic') or kernel is not None:
                # No MODULE_VERSION exists: -F version is never a valid query.
                raise ValueError('unexpected module metadata query: ' + repr(args))
            metadata = module_metadata(operands[0])
            if not metadata or not metadata.get(field):
                return 1
            if state['fail'].get('modinfo ' + field):
                return state['fail']['modinfo ' + field]
            print(metadata[field])
    elif command == 'modprobe':
        if '-r' in args or '--remove' in args:
            raise ValueError('module unload is forbidden')
        if args == ['-n', 'trammel']:
            return 0 if usable_module() else 1
        if args != ['trammel']:
            raise ValueError('unexpected modprobe arguments')
        if state['fail'].get('modprobe'):
            return state['fail']['modprobe']
        if not usable_module():
            return 1
        state['loaded'] = True
        if not state['no_device']:
            private(str(root / 'dev/trammel')).touch()
    elif command == 'rmmod':
        raise ValueError('module unload is forbidden')
    elif command == 'depmod':
        return state['fail'].get('depmod', 0)
    elif command == 'systemctl':
        if args[0] == 'is-active':
            return 0 if state.get('agent_active', False) else 3
        if args[0] not in ('daemon-reload', 'reset-failed', 'enable', 'restart', 'start',
                           'stop', 'disable'):
            raise ValueError('unexpected systemctl operation: ' + repr(args))
        if (args[0] in ('restart', 'start') and 'dvagent.service' in args
                and state.get('startpre', True)):
            # Emulate ExecStartPre. A whole-helper lock would deadlock this nested call.
            result = subprocess.run(
                ['/bin/sh', str(root / 'usr/lib/datasafebox-cmd-cli/manage.sh'), 'ensure'],
                env=os.environ.copy(), cwd=root, timeout=5,
            )
            state.update(json.loads(state_path.read_text(encoding='utf-8')))
            if result.returncode == 0:
                state['agent_active'] = True
            return result.returncode
    elif command == 'getent':
        if args != ['group', 'dvweb']:
            raise ValueError('unexpected getent query')
        if state['group']:
            print('dvweb:x:991:')
        return 0 if state['group'] else 2
    elif command == 'id':
        if args == ['-u']:
            print('0')
        elif args == ['dvweb']:
            return 0 if state['user'] else 1
        else:
            raise ValueError('unexpected identity query')
    elif command in ('groupadd', 'useradd'):
        if args[-1] != 'dvweb':
            raise ValueError('unexpected identity mutation')
        if command == 'useradd':
            private(option('--home-dir'))
        state['group' if command == 'groupadd' else 'user'] = True
    elif command in ('mkdir', 'touch', 'rm', 'chmod', 'chown'):
        operands = [arg for arg in args if not arg.startswith('-')]
        if command in ('chmod', 'chown'):
            mode, operands = operands[0], operands[1:]
        for value in operands:
            path = private(value, follow=command != 'rm')
            if command == 'mkdir':
                path.mkdir(parents=True, exist_ok=True)
            elif command == 'touch':
                path.touch()
            elif command == 'rm':
                if path.exists() or path.is_symlink():
                    path.unlink()
            elif command == 'chmod':
                path.chmod(int(mode, 8))
            # chown records intent only; never changes host identities/ownership.
    elif command == 'sleep':
        pass  # Device polling is deterministic; no wall-clock sleeps in this fixture.
    else:
        raise ValueError('unapproved fixture command: ' + command)
    return 0

try:
    status = perform()
except (ValueError, OSError, subprocess.TimeoutExpired) as error:
    print('FIXTURE GUARD: ' + str(error), file=sys.stderr)
    state['guard_errors'].append(str(error))
    status = 125
state_path.write_text(json.dumps(state), encoding='utf-8')
sys.exit(status)
''', encoding="utf-8")
        dispatcher.chmod(0o755)
        for name in ("dkms", "systemctl", "modprobe", "modinfo", "rmmod", "lsmod", "uname", "depmod",
                     "getent", "id", "groupadd", "useradd", "mkdir", "touch", "rm",
                     "chmod", "chown", "sleep"):
            (self.bin / name).symlink_to(dispatcher)
        # Only read-only text tools may escape the fake dispatcher, by explicit name.
        # PATH never includes a host bin/sbin directory or an inherited fallback.
        for name in ("grep", "awk", "sed", "cut", "head", "tail", "tr", "basename", "dirname"):
            executable = shutil.which(name)
            if not executable:
                raise unittest.SkipTest("lifecycle fixture requires " + name)
            (self.bin / name).symlink_to(Path(executable).resolve())


class PackagingContract(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="trammel-packaging-test.")
        self.addCleanup(temp.cleanup)
        self.work = Path(temp.name)

    def lifecycle(self, name="lifecycle", web=True):
        if os.name != "posix" or not Path("/bin/sh").is_file():
            self.skipTest("sandboxed lifecycle fixtures require a POSIX shell")
        return _LifecycleSandbox(self.work / name, web=web)

    def assert_script_succeeds(self, result):
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assert_no_fixture_errors(result)

    def assert_script_fails(self, result):
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assert_no_fixture_errors(result)

    def assert_no_fixture_errors(self, result):
        output = result.stdout + result.stderr
        self.assertNotIn("FIXTURE GUARD:", output)
        self.assertNotIn("Traceback (most recent call last)", output)
        self.assertNotRegex(output, r": [\w.-]+: (?:command )?not found")

    def assert_no_module_unload(self, fixture):
        self.assertEqual(fixture.calls("rmmod"), [], fixture.events())
        self.assertFalse(any("-r" in event or "--remove" in event
                             for event in fixture.calls("modprobe")), fixture.events())

    def assert_no_generic_module_removal(self, fixture):
        module_root = (fixture.root / "lib/modules").as_posix() + "/"
        self.assertFalse(any(value.startswith(module_root) for event in fixture.calls("rm")
                             for value in event[1:]), fixture.events())

    def assert_not_reboot_ready(self, fixture):
        self.assertFalse((fixture.root / "run/reboot-required").exists())
        self.assertFalse((fixture.root / "run/reboot-required.pkgs").exists())
        self.assertNotIn(["modprobe", "trammel"], fixture.events())
        self.assert_no_module_unload(fixture)

    def assert_service_order(self, fixture, web=True):
        events = fixture.events()
        helper = events.index(["helper", "install"])
        reset = next(i for i, event in enumerate(events) if event[:2] == ["systemctl", "reset-failed"])
        starts = [(i, event[-1]) for i, event in enumerate(events)
                  if event[0] == "systemctl" and event[1] in ("start", "restart")]
        self.assertLess(helper, reset, events)
        self.assertEqual([service for _, service in starts],
                         ["dvagent.service", "dvweb.service"] if web else ["dvagent.service"], events)
        self.assertLess(reset, starts[0][0], events)
        if web:
            for command in ("groupadd", "useradd"):
                prepared = next(i for i, event in enumerate(events) if event[0] == command)
                self.assertLess(prepared, starts[0][0], events)

    def test_manage_registers_absent_module_once(self):
        fixture = self.lifecycle()
        self.assert_script_succeeds(fixture.manage())
        self.assertEqual(len(fixture.calls("dkms", "add")), 1, fixture.events())

    def test_manage_reuses_legacy_and_modern_registered_states(self):
        for style in ("legacy", "modern"):
            for state in ("added", "built", "installed"):
                with self.subTest(style=style, state=state):
                    fixture = self.lifecycle(style + "-" + state)
                    record = ("trammel, " if style == "legacy" else "trammel/") + fixture.version
                    if state != "added":
                        record += ", fixture-current, x86_64"
                    fixture.update(records=[record + ": " + state])
                    self.assert_script_succeeds(fixture.manage())
                    self.assertEqual(fixture.calls("dkms", "add"), [], fixture.events())

    def test_manage_repeated_install_does_not_reregister(self):
        fixture = self.lifecycle()
        for _ in range(2):
            self.assert_script_succeeds(fixture.manage())
        self.assertEqual(len(fixture.calls("dkms", "add")), 1, fixture.events())
        self.assertEqual(len(fixture.calls("dkms", "build")), 2, fixture.events())

    def test_manage_retries_failed_build_without_repeating_add(self):
        fixture = self.lifecycle()
        fixture.update(fail={"dkms build": 23})
        self.assert_script_fails(fixture.manage())
        fixture.update(fail={})
        self.assert_script_succeeds(fixture.manage())
        self.assertEqual(len(fixture.calls("dkms", "add")), 1, fixture.events())

    def test_manage_matches_exact_module_and_full_version(self):
        for style in ("legacy", "modern"):
            for module, version in (("trammel-extra", "9.8.7"), ("trammelx", "9.8.7"),
                                    ("tram", "9.8.7"), ("trammel", "9.8.70"),
                                    ("trammel", "9.8.7.1"), ("trammel", "9.8.7-rc1"),
                                    ("trammel", "9.8")):
                with self.subTest(style=style, module=module, version=version):
                    fixture = self.lifecycle(style + "-" + module + "-" + version)
                    separator = ", " if style == "legacy" else "/"
                    fixture.update(records=[module + separator + version + ": added"])
                    self.assert_script_succeeds(fixture.manage())
                    self.assertEqual(len(fixture.calls("dkms", "add")), 1, fixture.events())

    def test_manage_preserves_status_failure_even_with_matching_stdout(self):
        fixture = self.lifecycle()
        fixture.update(records=["trammel/9.8.7: added"], query_rc=17)
        self.assert_script_fails(fixture.manage())
        self.assertEqual([event[1] for event in fixture.calls("dkms")], ["status"], fixture.events())

    def test_manage_rejects_broken_records_even_when_healthy_record_precedes_them(self):
        for style in ("legacy", "modern"):
            with self.subTest(style=style):
                fixture = self.lifecycle(style)
                prefix = "trammel, 9.8.7" if style == "legacy" else "trammel/9.8.7"
                fixture.update(records=[prefix + ", fixture-current, x86_64: installed",
                                        prefix + ": broken"])
                self.assert_script_fails(fixture.manage())
                self.assertEqual([event[1] for event in fixture.calls("dkms")], ["status"], fixture.events())

    def test_manage_rejects_malformed_status_instead_of_guessing_registration(self):
        for index, record in enumerate(("trammel/9.8.7", "trammel, 9.8.7:",
                                        "trammel/9.8.7: unknown", "unparseable dkms output")):
            with self.subTest(record=record):
                fixture = self.lifecycle("malformed-" + str(index))
                fixture.update(records=[record])
                self.assert_script_fails(fixture.manage())
                self.assertEqual([event[1] for event in fixture.calls("dkms")], ["status"], fixture.events())

    def test_manage_preserves_add_failure_without_attempting_build(self):
        fixture = self.lifecycle()
        fixture.update(fail={"dkms add": 21})
        self.assert_script_fails(fixture.manage())
        self.assertEqual([event[1] for event in fixture.calls("dkms")], ["status", "add"], fixture.events())

    def test_manage_preserves_build_failure_without_attempting_install(self):
        fixture = self.lifecycle()
        fixture.update(fail={"dkms build": 22})
        self.assert_script_fails(fixture.manage())
        self.assertEqual(fixture.calls("dkms", "install"), [], fixture.events())
        self.assertEqual(fixture.calls("modprobe"), [], fixture.events())

    def test_manage_preserves_install_failure_without_loading_module(self):
        fixture = self.lifecycle()
        fixture.update(fail={"dkms install": 24})
        self.assert_script_fails(fixture.manage())
        self.assertEqual(fixture.calls("modprobe"), [], fixture.events())

    def test_manage_preserves_module_load_failure(self):
        fixture = self.lifecycle()
        fixture.update(fail={"modprobe": 25})
        self.assert_script_fails(fixture.manage())
        self.assertEqual(fixture.calls("modprobe"), [["modprobe", "trammel"]], fixture.events())

    def test_manage_preserves_missing_device_failure(self):
        fixture = self.lifecycle()
        fixture.update(no_device=True)
        self.assert_script_fails(fixture.manage())
        self.assertTrue(fixture.calls("sleep"), fixture.events())

    def test_manage_explicit_install_refreshes_build_before_forced_install(self):
        fixture = self.lifecycle()
        fixture.update(records=["trammel/9.8.7, fixture-current, x86_64: installed"])
        fixture.seed_module()
        self.assert_script_succeeds(fixture.manage())
        operations = [event for event in fixture.calls("dkms") if event[1] in ("build", "install")]
        self.assertEqual([event[1] for event in operations], ["build", "install"], fixture.events())
        for operation in operations:
            self.assertIn("--force", operation)
            self.assertEqual(operation[operation.index("-k") + 1], fixture.kernel)

    def test_manage_ensure_reuses_discoverable_module_without_dkms(self):
        fixture = self.lifecycle()
        fixture.seed_module()
        self.assert_script_succeeds(fixture.manage("ensure"))
        self.assertEqual(fixture.calls("dkms"), [], fixture.events())
        self.assertEqual([event for event in fixture.calls("modprobe") if "-n" not in event],
                         [["modprobe", "trammel"]], fixture.events())

    def test_manage_ensure_reuses_loaded_module_without_dkms_or_modprobe(self):
        fixture = self.lifecycle()
        fixture.update(loaded=True)
        fixture.seed_module()
        self.assert_script_succeeds(fixture.manage("ensure"))
        self.assertEqual(fixture.calls("dkms") + fixture.calls("modprobe"), [], fixture.events())

    def test_manage_ensure_builds_missing_module_without_duplicate_registration(self):
        fixture = self.lifecycle()
        fixture.update(records=["trammel, 9.8.7: added"])
        self.assert_script_succeeds(fixture.manage("ensure"))
        self.assertEqual(fixture.calls("dkms", "add"), [], fixture.events())
        self.assertTrue(fixture.calls("dkms", "install"), fixture.events())

    def test_manage_and_package_install_never_attempt_other_installed_kernels(self):
        for entrypoint in ("install", "ensure", "rpm-posttrans", "deb-postinst"):
            with self.subTest(entrypoint=entrypoint):
                fixture = self.lifecycle(entrypoint)
                fixture.seed_other_kernels()
                if entrypoint == "rpm-posttrans":
                    result = fixture.run(fixture.rpm_scripts()["posttrans"], "1")
                elif entrypoint == "deb-postinst":
                    result = fixture.run(fixture.deb_postinst(), "configure")
                else:
                    result = fixture.manage(entrypoint)
                self.assert_script_succeeds(result)
                operations = [event for event in fixture.calls("dkms")
                              if event[1] in ("build", "install")]
                self.assertTrue(operations, fixture.events())
                for operation in operations:
                    self.assertIn("-k", operation)
                    self.assertEqual(operation[operation.index("-k") + 1], fixture.kernel)
                state = json.loads(fixture.state_path.read_text(encoding="utf-8"))
                for other in ("fixture-other", "fixture-newer"):
                    self.assertIn("trammel/9.8.7, " + other + ", x86_64: installed", state["records"])

    def test_manage_active_agent_restart_allows_nested_ensure_without_deadlock(self):
        fixture = self.lifecycle()
        fixture.update(agent_active=True)
        self.assert_script_succeeds(fixture.manage())
        self.assertEqual(fixture.calls("systemctl", "restart"),
                         [["systemctl", "restart", "dvagent.service"]], fixture.events())
        self.assertIn(["helper", "ensure"], fixture.events())
        self.assertEqual(len(fixture.calls("dkms", "add")), 1, fixture.events())

    def test_manage_loaded_self_pinned_module_marks_reboot_without_unload(self):
        fixture = self.lifecycle()
        fixture.update(loaded=True,
                       records=["trammel/9.8.7, fixture-current, x86_64: installed"])
        fixture.seed_module()
        result = fixture.manage()
        self.assert_script_succeeds(result)
        self.assertTrue((fixture.root / "run/reboot-required").is_file())
        self.assertIn("datasafebox-cmd-cli", (fixture.root / "run/reboot-required.pkgs").read_text())
        self.assertEqual(fixture.calls("modprobe") + fixture.calls("rmmod"), [], fixture.events())
        self.assertIn("REBOOT REQUIRED", result.stderr)

    def test_manage_keeps_installed_module_in_both_dkms_layouts_after_repeated_install(self):
        for layout in ("extra", "updates/dkms"):
            for loaded in (False, True):
                with self.subTest(layout=layout, loaded=loaded):
                    fixture = self.lifecycle(layout.replace("/", "-") + str(loaded))
                    fixture.update(layout=layout, loaded=loaded)
                    path = fixture.root / "lib/modules" / fixture.kernel / layout / "trammel.ko"
                    for _ in range(2):
                        self.assert_script_succeeds(fixture.manage())
                        self.assertTrue(path.is_file(), fixture.events())
                        self.assertIn(b'"name": "trammel"', path.read_bytes())
                    self.assert_no_generic_module_removal(fixture)
                    self.assert_no_module_unload(fixture)

    def test_manage_preserves_existing_module_symlink_after_install(self):
        fixture = self.lifecycle()
        path = fixture.seed_module(link=True)
        fixture.update(loaded=True)
        self.assert_script_succeeds(fixture.manage())
        self.assertTrue(path.is_symlink(), fixture.events())
        self.assertTrue(path.is_file(), fixture.events())
        self.assert_no_generic_module_removal(fixture)

    def test_manage_preserves_preexisting_module_bytes_when_build_or_install_fails(self):
        for action in ("build", "install"):
            for layout in ("extra", "updates/dkms"):
                with self.subTest(action=action, layout=layout):
                    fixture = self.lifecycle(action + layout.replace("/", "-"))
                    path = fixture.seed_module(layout=layout, owner=None)
                    before = path.read_bytes()
                    fixture.update(loaded=True, fail={"dkms " + action: 38})
                    self.assert_script_fails(fixture.manage())
                    self.assertEqual(path.read_bytes(), before)
                    self.assert_no_generic_module_removal(fixture)
                    self.assert_not_reboot_ready(fixture)

    def test_manage_rejects_dkms_success_without_module_file_before_load_or_reboot_marker(self):
        for loaded in (False, True):
            with self.subTest(loaded=loaded):
                fixture = self.lifecycle(str(loaded))
                fixture.update(loaded=loaded, disk_fault="missing_file")
                self.assert_script_fails(fixture.manage())
                self.assertTrue(fixture.calls("dkms", "install"), fixture.events())
                self.assert_not_reboot_ready(fixture)

    def test_manage_rejects_missing_or_mismatched_module_metadata_before_success(self):
        for fault in ("missing_metadata", "wrong_name", "wrong_kernel", "broken_link"):
            for loaded in (False, True):
                with self.subTest(fault=fault, loaded=loaded):
                    fixture = self.lifecycle(fault + str(loaded))
                    fixture.update(loaded=loaded, disk_fault=fault)
                    self.assert_script_fails(fixture.manage())
                    self.assert_not_reboot_ready(fixture)

    def test_manage_propagates_module_path_and_metadata_query_failures(self):
        for query in ("modinfo", "modinfo name", "modinfo vermagic"):
            for loaded in (False, True):
                with self.subTest(query=query, loaded=loaded):
                    fixture = self.lifecycle(query.replace(" ", "-") + str(loaded))
                    fixture.update(loaded=loaded, fail={query: 39})
                    self.assert_script_fails(fixture.manage())
                    self.assert_not_reboot_ready(fixture)

    def test_manage_propagates_depmod_failure_before_load_or_reboot_marker(self):
        for loaded in (False, True):
            with self.subTest(loaded=loaded):
                fixture = self.lifecycle(str(loaded))
                fixture.update(loaded=loaded, fail={"depmod": 40})
                self.assert_script_fails(fixture.manage())
                self.assertTrue(fixture.calls("depmod"), fixture.events())
                self.assert_not_reboot_ready(fixture)

    def test_manage_checks_depmod_and_disk_metadata_before_loading(self):
        fixture = self.lifecycle()
        self.assert_script_succeeds(fixture.manage())
        events = fixture.events()
        install = next(i for i, event in enumerate(events) if event[:2] == ["dkms", "install"])
        depmod = next(i for i, event in enumerate(events) if event[0] == "depmod")
        metadata = [i for i, event in enumerate(events) if event[0] == "modinfo"]
        load = events.index(["modprobe", "trammel"])
        self.assertTrue(metadata, events)
        self.assertLess(install, depmod, events)
        self.assertLess(depmod, min(metadata), events)
        self.assertLess(max(metadata), load, events)

    def test_manage_ensure_repairs_loaded_module_missing_from_disk_without_unloading(self):
        fixture = self.lifecycle()
        fixture.update(loaded=True, records=["trammel/9.8.7: added"])
        self.assert_script_succeeds(fixture.manage("ensure"))
        path = fixture.root / "lib/modules" / fixture.kernel / "extra/trammel.ko"
        self.assertTrue(path.is_file(), fixture.events())
        self.assertEqual(fixture.calls("dkms", "add"), [], fixture.events())
        self.assertTrue(fixture.calls("dkms", "install"), fixture.events())
        self.assertEqual(fixture.calls("modprobe"), [], fixture.events())
        self.assert_no_module_unload(fixture)

    def test_manage_ensure_rejects_failed_repair_of_loaded_module_missing_from_disk(self):
        for failure in ("install", "missing_file", "wrong_name", "depmod"):
            with self.subTest(failure=failure):
                fixture = self.lifecycle(failure)
                fixture.update(loaded=True)
                if failure == "install":
                    fixture.update(fail={"dkms install": 41})
                elif failure == "depmod":
                    fixture.update(fail={"depmod": 42})
                else:
                    fixture.update(disk_fault=failure)
                self.assert_script_fails(fixture.manage("ensure"))
                self.assertTrue(fixture.calls("dkms", "install"), fixture.events())
                self.assert_not_reboot_ready(fixture)

    def test_manage_ensure_repairs_invalid_existing_metadata_instead_of_reusing_it(self):
        for loaded in (False, True):
            with self.subTest(loaded=loaded):
                fixture = self.lifecycle(str(loaded))
                path = fixture.seed_module(name="not_trammel")
                fixture.update(loaded=loaded)
                self.assert_script_succeeds(fixture.manage("ensure"))
                self.assertTrue(fixture.calls("dkms", "install"), fixture.events())
                self.assertIn(b'"name": "trammel"', path.read_bytes())
                self.assert_no_module_unload(fixture)

    def test_manage_ensure_accepts_valid_compressed_and_symlinked_module_files(self):
        for suffix in ("", ".gz", ".xz"):
            for link in (False, True):
                for loaded in (False, True):
                    with self.subTest(suffix=suffix, link=link, loaded=loaded):
                        fixture = self.lifecycle((suffix or "plain") + str(link) + str(loaded))
                        path = fixture.seed_module(layout="updates/dkms", suffix=suffix, link=link)
                        before = path.read_bytes()
                        fixture.update(loaded=loaded)
                        self.assert_script_succeeds(fixture.manage("ensure"))
                        self.assertEqual(fixture.calls("dkms"), [], fixture.events())
                        self.assertEqual(path.read_bytes(), before)
                        self.assertEqual(path.is_symlink(), link)

    def test_manage_ensure_does_not_reuse_a_broken_module_symlink(self):
        fixture = self.lifecycle()
        path = fixture.seed_module(link=True, broken=True)
        fixture.update(loaded=True, fail={"dkms install": 43})
        self.assert_script_fails(fixture.manage("ensure"))
        self.assertTrue(path.is_symlink())
        self.assertTrue(fixture.calls("dkms", "install"), fixture.events())
        self.assert_not_reboot_ready(fixture)

    def test_manage_ensure_preserves_load_and_device_failure_after_disk_validation(self):
        for failure in ("load", "device"):
            with self.subTest(failure=failure):
                fixture = self.lifecycle(failure)
                fixture.seed_module()
                fixture.update(fail={"modprobe": 44} if failure == "load" else {},
                               no_device=failure == "device")
                self.assert_script_fails(fixture.manage("ensure"))
                self.assertEqual(fixture.calls("dkms"), [], fixture.events())
                self.assertIn(["modprobe", "trammel"], fixture.events())

    def test_manage_ensure_restarts_active_agent_after_loading_a_valid_disk_module(self):
        fixture = self.lifecycle()
        fixture.seed_module()
        fixture.update(agent_active=True)
        self.assert_script_succeeds(fixture.manage("ensure"))
        self.assertEqual(fixture.calls("systemctl", "restart"),
                         [["systemctl", "restart", "dvagent.service"]], fixture.events())
        self.assertEqual(fixture.calls("dkms"), [], fixture.events())
        self.assertIn(["helper", "ensure"], fixture.events())

    def test_rpm_post_prepares_identities_without_starting_either_service(self):
        fixture = self.lifecycle()
        scripts = fixture.rpm_scripts()
        self.assert_script_succeeds(fixture.run(scripts["post"], "1"))
        self.assertEqual(fixture.calls("helper"), [], fixture.events())
        self.assertEqual([event for event in fixture.calls("systemctl")
                          if event[1] in ("start", "restart", "reset-failed")], [], fixture.events())
        self.assertEqual(len(fixture.calls("groupadd")), 1, fixture.events())
        self.assertEqual(len(fixture.calls("useradd")), 1, fixture.events())

    def test_rpm_clean_install_sets_up_module_before_reset_and_ordered_starts(self):
        fixture = self.lifecycle()
        scripts = fixture.rpm_scripts()
        self.assert_script_succeeds(fixture.run(scripts["post"], "1"))
        self.assert_script_succeeds(fixture.run(scripts["posttrans"], "1"))
        self.assert_service_order(fixture)
        self.assertEqual(len(fixture.calls("dkms", "add")), 1, fixture.events())
        self.assertIn(["helper", "ensure"], fixture.events())

    def test_rpm_repeated_lifecycle_does_not_repeat_dkms_add(self):
        fixture = self.lifecycle()
        scripts = fixture.rpm_scripts()
        for count in ("1", "2"):
            self.assert_script_succeeds(fixture.run(scripts["post"], count))
            self.assert_script_succeeds(fixture.run(scripts["posttrans"], count))
        self.assertEqual(len(fixture.calls("dkms", "add")), 1, fixture.events())
        self.assertEqual(len(fixture.calls("dkms", "build")), 2, fixture.events())
        self.assertEqual(len(fixture.calls("groupadd")), 1, fixture.events())
        self.assertTrue((fixture.root / "run/reboot-required").is_file())

    def test_rpm_posttrans_starts_only_agent_when_web_binary_is_absent(self):
        fixture = self.lifecycle(web=False)
        scripts = fixture.rpm_scripts()
        self.assert_script_succeeds(fixture.run(scripts["post"], "1"))
        self.assert_script_succeeds(fixture.run(scripts["posttrans"], "1"))
        self.assert_service_order(fixture, web=False)
        self.assertEqual(fixture.calls("groupadd") + fixture.calls("useradd"), [], fixture.events())

    def test_rpm_posttrans_preserves_missing_or_failed_helper_with_successful_systemctl(self):
        for kind in ("missing", "nonzero"):
            with self.subTest(helper=kind):
                fixture = self.lifecycle(kind)
                scripts = fixture.rpm_scripts()
                fixture.update(startpre=False)
                self.assert_script_succeeds(fixture.run(scripts["post"], "1"))
                if kind == "missing":
                    fixture.helper.unlink()
                else:
                    fixture.helper.write_text(
                        '#!/bin/sh\nprintf \'["helper", "%s"]\\n\' "$1" >> "$FIXTURE_ROOT/events.jsonl"\n'
                        'exit 37\n', encoding="utf-8")
                result = fixture.run(scripts["posttrans"], "1")
                self.assert_script_fails(result)
                starts = [event[-1] for event in fixture.calls("systemctl") if event[1] in ("start", "restart")]
                self.assertEqual(starts, ["dvagent.service", "dvweb.service"], fixture.events())
                self.assertIn("ERROR:", result.stderr)

    def test_deb_shared_helper_is_idempotent_and_preserves_service_order(self):
        fixture = self.lifecycle()
        postinst = fixture.deb_postinst()
        self.assert_script_succeeds(fixture.run(postinst, "configure"))
        self.assert_service_order(fixture)
        self.assert_script_succeeds(fixture.run(postinst, "reconfigure"))
        self.assertEqual(len(fixture.calls("dkms", "add")), 1, fixture.events())
        self.assertEqual(len(fixture.calls("dkms", "build")), 2, fixture.events())

    def test_deb_shared_helper_failure_is_not_hidden_by_successful_service_setup(self):
        fixture = self.lifecycle()
        postinst = fixture.deb_postinst()
        fixture.update(fail={"dkms build": 29}, startpre=False)
        self.assert_script_fails(fixture.run(postinst, "configure"))
        self.assert_service_order(fixture)

    def test_package_repeated_install_keeps_current_kernel_file_in_both_layouts(self):
        for package in ("rpm", "deb"):
            for layout in ("extra", "updates/dkms"):
                for loaded in (False, True):
                    with self.subTest(package=package, layout=layout, loaded=loaded):
                        fixture = self.lifecycle(package + layout.replace("/", "-") + str(loaded))
                        fixture.update(layout=layout, loaded=loaded)
                        path = fixture.root / "lib/modules" / fixture.kernel / layout / "trammel.ko"
                        scripts = fixture.rpm_scripts() if package == "rpm" else fixture.deb_scripts()
                        for count in ("1", "2"):
                            if package == "rpm":
                                self.assert_script_succeeds(fixture.run(scripts["post"], count))
                                result = fixture.run(scripts["posttrans"], count)
                            else:
                                result = fixture.run(scripts["postinst"], "configure")
                            self.assert_script_succeeds(result)
                            self.assertTrue(path.is_file(), fixture.events())
                        self.assert_no_generic_module_removal(fixture)
                        self.assert_no_module_unload(fixture)

    @staticmethod
    def cleanup_script(fixture, entrypoint):
        if entrypoint == "helper":
            return fixture.helper
        kind, section = entrypoint.split("-")
        return (fixture.rpm_scripts() if kind == "rpm" else fixture.deb_scripts())[section]

    def test_removal_and_upgrade_scripts_keep_unknown_or_newer_extra_module_bytes(self):
        cases = (("helper", "remove"), ("rpm-preun", "0"), ("rpm-preun", "1"),
                 ("rpm-postun", "0"), ("rpm-postun", "1"),
                 ("deb-prerm", "remove"), ("deb-prerm", "upgrade"),
                 ("deb-prerm", "deconfigure"), ("deb-postrm", "remove"),
                 ("deb-postrm", "purge"), ("deb-postrm", "upgrade"),
                 ("deb-postrm", "failed-upgrade"), ("deb-postrm", "abort-install"),
                 ("deb-postrm", "abort-upgrade"), ("deb-postrm", "disappear"))
        for entrypoint, action in cases:
            for owner in (None, "10.0.0"):
                with self.subTest(entrypoint=entrypoint, action=action, owner=owner):
                    fixture = self.lifecycle(entrypoint + action + str(owner))
                    path = fixture.seed_module(owner=owner)
                    before = path.read_bytes()
                    fixture.update(loaded=True, records=["trammel/9.8.7: added",
                                                        "trammel/10.0.0, fixture-current, x86_64: installed"])
                    self.assert_script_succeeds(fixture.run(self.cleanup_script(fixture, entrypoint), action))
                    self.assertEqual(path.read_bytes(), before)
                    self.assert_no_generic_module_removal(fixture)
                    self.assert_no_module_unload(fixture)
                    state = json.loads(fixture.state_path.read_text(encoding="utf-8"))
                    self.assertIn("trammel/10.0.0, fixture-current, x86_64: installed", state["records"])

    def test_rpm_same_module_version_upgrade_keeps_new_dkms_file_and_registration(self):
        for layout in ("extra", "updates/dkms"):
            with self.subTest(layout=layout):
                fixture = self.lifecycle(layout.replace("/", "-"))
                path = fixture.seed_module(layout=layout)
                fixture.update(loaded=True, records=["trammel/9.8.7, fixture-current, x86_64: installed"])
                scripts = fixture.rpm_scripts()
                for section in ("preun", "postun"):
                    self.assert_script_succeeds(fixture.run(scripts[section], "1"))
                self.assertTrue(path.is_file(), fixture.events())
                self.assertEqual(fixture.calls("dkms", "remove"), [], fixture.events())
                self.assert_no_generic_module_removal(fixture)
                self.assert_no_module_unload(fixture)

    def test_version_scoped_cleanup_removes_only_owned_files_not_newer_extra_module(self):
        for entrypoint, action in (("helper", "remove"), ("rpm-postun", "1"),
                                   ("deb-prerm", "upgrade"), ("deb-postrm", "upgrade")):
            with self.subTest(entrypoint=entrypoint):
                fixture = self.lifecycle(entrypoint)
                newer = fixture.seed_module(owner="10.0.0")
                owned = fixture.seed_module(layout="updates/dkms")
                newer_bytes = newer.read_bytes()
                fixture.update(records=["trammel/9.8.7: added", "trammel/10.0.0: added"])
                if entrypoint == "rpm-postun":
                    fixture.source.rmdir()  # The old source path disappears on a version-changing upgrade.
                self.assert_script_succeeds(fixture.run(self.cleanup_script(fixture, entrypoint), action))
                self.assertFalse(owned.exists(), fixture.events())
                self.assertEqual(newer.read_bytes(), newer_bytes)
                self.assertEqual(fixture.calls("dkms", "remove"),
                                 [["dkms", "remove", "-m", "trammel", "-v", fixture.version, "--all"]],
                                 fixture.events())
                self.assert_no_generic_module_removal(fixture)

    def test_version_scoped_cleanup_keeps_replaced_files_with_matching_kernel_metadata(self):
        fixture = self.lifecycle()
        path = fixture.seed_module()
        # Same name/vermagic does not establish ownership of replaced bytes.
        replacement = path.read_bytes() + b"\n"
        path.write_bytes(replacement)
        self.assert_script_succeeds(fixture.manage("remove"))
        self.assertEqual(path.read_bytes(), replacement)
        self.assert_no_generic_module_removal(fixture)

    def test_upgrade_cleanup_preserves_autoload_configuration(self):
        for entrypoint, action in (("rpm-preun", "1"), ("rpm-postun", "1"),
                                   ("deb-prerm", "upgrade"), ("deb-postrm", "upgrade")):
            with self.subTest(entrypoint=entrypoint):
                fixture = self.lifecycle(entrypoint)
                autoload = fixture.root / "etc/modules-load.d/datasafebox-trammel.conf"
                autoload.parent.mkdir(parents=True)
                autoload.write_bytes(b"trammel\n")
                self.assert_script_succeeds(fixture.run(self.cleanup_script(fixture, entrypoint), action))
                self.assertEqual(autoload.read_bytes(), b"trammel\n")

    def test_removal_cleanup_stops_web_before_agent_and_never_unloads_module(self):
        for entrypoint, action in (("rpm-preun", "0"), ("deb-prerm", "remove")):
            with self.subTest(entrypoint=entrypoint):
                fixture = self.lifecycle(entrypoint)
                fixture.update(loaded=True)
                self.assert_script_succeeds(fixture.run(self.cleanup_script(fixture, entrypoint), action))
                self.assertEqual(fixture.calls("systemctl", "stop"),
                                 [["systemctl", "stop", "dvweb.service"],
                                  ["systemctl", "stop", "dvagent.service"]], fixture.events())
                self.assertEqual(fixture.calls("systemctl", "disable"),
                                 [["systemctl", "disable", "dvweb.service"],
                                  ["systemctl", "disable", "dvagent.service"]], fixture.events())
                self.assert_no_module_unload(fixture)

    def test_systemd_staging_normalizes_whole_units_to_lf_in_rpm_and_deb_directories(self):
        canonical = {name: (ROOT / "packaging" / name).read_bytes().replace(b"\r\n", b"\n")
                     for name in ("dvagent.service", "dvweb.service")}
        for ending in (b"\n", b"\r\n"):
            for unit_dir in ("/lib/systemd/system", "/usr/lib/systemd/system"):
                for web in (False, True):
                    with self.subTest(ending=ending, unit_dir=unit_dir, web=web):
                        name = str(len(ending)) + unit_dir.replace("/", "-") + str(web)
                        source, stage = self.work / (name + "-source"), self.work / (name + "-stage")
                        (source / "packaging").mkdir(parents=True)
                        for unit, payload in canonical.items():
                            if unit == "dvweb.service" and not web:
                                continue  # A CLI-only package does not require the web unit source.
                            (source / "packaging" / unit).write_bytes(payload.replace(b"\n", ending))
                        run_stage('ROOT_DIR="$1"\nSTAGE_DIR="$2"\nSYSTEMD_UNIT_DIR="$3"\n'
                                  'DVWEBD_BIN_SOURCE="$4"\ninstall_systemd_unit\n',
                                  source, stage, unit_dir, "fixture-web" if web else "")
                        target = stage / unit_dir.lstrip("/")
                        expected = ["dvagent.service", "dvweb.service"] if web else ["dvagent.service"]
                        self.assertEqual(sorted(path.name for path in target.iterdir()), sorted(expected))
                        for unit in expected:
                            output = target / unit
                            self.assertEqual(output.read_bytes(), canonical[unit])
                            self.assertNotIn(b"\r\n", output.read_bytes())
                            if os.name == "posix":
                                self.assertEqual(output.stat().st_mode & 0o777, 0o644)

    def test_systemd_staging_preserves_carriage_returns_that_are_not_line_endings(self):
        source, stage = self.work / "unit-source", self.work / "unit-stage"
        (source / "packaging").mkdir(parents=True)
        canonical = b"[Unit]\n# internal\rcarriage return\n[Service]\nExecStart=/bin/true\n"
        (source / "packaging/dvagent.service").write_bytes(canonical.replace(b"\n", b"\r\n"))
        run_stage('ROOT_DIR="$1"\nSTAGE_DIR="$2"\nSYSTEMD_UNIT_DIR=/lib/systemd/system\n'
                  'DVWEBD_BIN_SOURCE=""\ninstall_systemd_unit\n', source, stage)
        self.assertEqual((stage / "lib/systemd/system/dvagent.service").read_bytes(), canonical)

    def test_web_unit_uses_single_line_execstart_without_relaxing_service_contract(self):
        unit = (ROOT / "packaging/dvweb.service").read_text(encoding="utf-8")
        directives = [line for line in unit.splitlines() if line and not line.startswith("#")]
        self.assertEqual([line for line in directives if line.startswith("ExecStart=")], [
            "ExecStart=/opt/datasafebox-cmd-cli/bin/dvwebd --static-root /opt/datasafebox-cmd-cli/web",
        ])
        for directive in ("After=network-online.target dvagent.service", "Requires=dvagent.service",
                          "Wants=network-online.target", "StartLimitIntervalSec=300", "StartLimitBurst=5",
                          "Type=simple", "User=dvweb", "Group=dvweb", "Environment=HOME=/var/lib/dvweb",
                          "Environment=LD_LIBRARY_PATH=/opt/datasafebox-cmd-cli/lib", "Environment=DV_ENV=prod",
                          "Restart=on-failure", "RestartSec=2", "NoNewPrivileges=true", "PrivateTmp=true",
                          "ProtectSystem=strict", "ProtectHome=true", "ReadWritePaths=/var/lib/dvweb",
                          "ProtectKernelTunables=true", "ProtectKernelModules=true", "ProtectControlGroups=true",
                          "RestrictSUIDSGID=true", "WantedBy=multi-user.target"):
            self.assertIn(directive, directives)
        # This checks the byte/directive contract, not systemd 239 parser acceptance.

    def test_lifecycle_module_queries_stop_succeeding_when_the_file_is_deleted(self):
        for command, arguments in (("modinfo", ("-k", "fixture-current", "-n", "trammel")),
                                   ("modinfo", ("trammel", "-n", "-k", "fixture-current")),
                                   ("modprobe", ("-n", "trammel")), ("modprobe", ("trammel",))):
            with self.subTest(command=command, arguments=arguments):
                fixture = self.lifecycle(command + "-" + str(len(arguments)) + "-" + arguments[0])
                path = fixture.seed_module()
                path.unlink()  # The private ownership ledger deliberately still exists.
                result = subprocess.run(
                    [str(fixture.bin / command), *arguments], cwd=fixture.root, env=fixture.env,
                    text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=5,
                )
                self.assert_script_fails(result)

    def test_lifecycle_fixture_reports_guard_failures_even_when_scriptlet_hides_stderr(self):
        fixture = self.lifecycle()
        script = fixture.root / "hidden-guard.sh"
        script.write_text("#!/bin/sh\nmodprobe -r trammel >/dev/null 2>&1 || true\n", encoding="utf-8")
        result = fixture.run(script)
        self.assertIn("FIXTURE GUARD:", result.stderr)
        self.assertIn("module unload is forbidden", result.stderr)

    def test_lifecycle_fixture_refuses_nonprivate_filesystem_writes(self):
        fixture = self.lifecycle()
        result = subprocess.run(
            [str(fixture.bin / "mkdir"), "-p", "/etc/datasafebox-fixture-must-not-exist"],
            cwd=fixture.root, env=fixture.env, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=5,
        )
        self.assertEqual(result.returncode, 125, result.stdout + result.stderr)
        self.assertIn("refusing non-private path", result.stderr)

    def write_makefile(self):
        run_stage('DKMS_STAGE_SOURCE_DIR="$1"\nwrite_bundled_trammel_makefile', self.work)
        return (self.work / "Makefile").read_text(encoding="utf-8")

    def make_contract(self, **variables):
        if not shutil.which("make"):
            self.skipTest("host make unavailable")
        # Fake kbuild's probe evaluator: inspect the generated command, never compile.
        query = self.work / "query.mk"
        query.write_text(
            "try-run = $(info PROBE=$(1))$(if $(findstring unaudited legacy topology architecture,$(1)),0,$(if $(and $(TEST_MISSING_HOOK),$(findstring ->$(TEST_MISSING_HOOK),$(1))),0,$(if $(findstring file_ioctl_compat,$(1)),$(TEST_COMPAT),$(TEST_NATIVE))))\n"
            "KDIR = " + str(self.work / "missing-kdir") + '\n'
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

    def real_probe_contract(self, makefile, missing_hook=None, missing_owner=None, wrong_signature=None):
        compiler = shutil.which("cc")
        if not compiler:
            self.skipTest("host C compiler unavailable")
        hooks = ("file_ioctl", "file_ioctl_compat", *TOPOLOGY_HOOKS, *NFS_HOOKS)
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
        # Mirror ioctl and NFS mount-option callback signatures exactly.
        header = "struct file;\nstruct super_block;\nstruct hlist_head { void *first; };\n"
        header += "struct security_hook_heads {\n"
        header += "".join(f"    struct hlist_head {hook};\n" for hook in head_fields)
        header += "};\nunion security_list_options {\n"
        nfs_callbacks = {
            "sb_set_mnt_opts": "    int (*sb_set_mnt_opts)(struct super_block *, void *, unsigned long, unsigned long *);\n",
            "sb_clone_mnt_opts": "    int (*sb_clone_mnt_opts)(const struct super_block *, struct super_block *, unsigned long, unsigned long *);\n",
        }
        header += "".join(
            nfs_callbacks[hook] if hook in nfs_callbacks and hook != wrong_signature else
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
        self.assertIn("-DFT_LSM_HAS_NFS_MOUNT_OPTS=1", complete)
        # Missing public NFS/ftrace headers must not enable the optional guard.
        for macro in NFS_PROBES[1:]:
            self.assertIn("-D" + macro + "=0", complete)

        for hook in ("file_ioctl", "file_ioctl_compat", *TOPOLOGY_HOOKS, *NFS_HOOKS):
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
                    elif hook in NFS_HOOKS:
                        self.assertIn("-DFT_LSM_HAS_NFS_MOUNT_OPTS=0", flags)
                        self.assertIn("-DFT_LSM_HAS_DIRECTORY_TOPOLOGY=1", flags)
                    else:
                        self.assertIn("-DFT_LSM_HAS_FILE_IOCTL=1", flags)
                        self.assertIn("-DFT_LSM_HAS_FILE_IOCTL_COMPAT=1", flags)
                        self.assertNotIn("-DFT_LSM_HAS_DIRECTORY_TOPOLOGY", flags)
        for hook in NFS_HOOKS:
            with self.subTest(wrong_signature=hook):
                flags = self.real_probe_contract(makefile, wrong_signature=hook)
                self.assertIn("-DFT_LSM_HAS_NFS_MOUNT_OPTS=0", flags)

    def test_raw_guard_keeps_fail_closed_capability_checks(self):
        raw_guard = KERNEL_SOURCE / "src/guards/raw_guard.c"
        compat = KERNEL_SOURCE / "include/kernel_compat.h"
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
        self.assertIn("FT_IOCTL_AUDITED_SHARED_DISPATCH == 1", header)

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
        # Only NFS lifecycle interception has an explicit audited-version scope;
        # ioctl/topology/genl still depend on actual interfaces, not releases.
        version_probes = [line for line in makefile.splitlines() if "KERNEL_VERSION" in line]
        self.assertEqual(len(version_probes), 1)
        self.assertTrue(version_probes[0].startswith("ccflags-y += -DFT_NFS_MOUNT_API="))
        self.assertIn(r"KERNEL_VERSION(5\054 4\054 0)", version_probes[0])
        self.assertIn(r"KERNEL_VERSION(5\054 5\054 0)", version_probes[0])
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
                self.assertIn(f"-DFT_IOCTL_AUDITED_SHARED_DISPATCH={native}", output)
                self.assertIn(f"-DFT_IOCTL_AUDITED_X32={native}", output)
                self.assertIn(f"-DFT_GENL_AUDITED_RECEIVER_LIFETIME={native}", output)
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
        def snippet(text, start_marker, end_marker):
            start = text.index(start_marker)
            end = text.index("\n", text.index(end_marker, start)) + 1
            return text[start:end]
        actual = production.read_text(encoding="utf-8")
        expected = self.write_makefile()
        actual_block = snippet(
            actual,
            "ft_squote =",
            "ccflags-y += -Werror=incompatible-pointer-types",
        )
        expected_block = snippet(
            expected,
            "ft_squote =",
            "ccflags-y += -Werror=incompatible-pointer-types",
        )
        self.assertEqual(actual_block, expected_block)
        for macro in (*API_PROBES, *PROBES, *GENL_PROBES, *AUDIT_PROBES, *BUILD_OPTION_PROBES):
            self.assertIn("-D" + macro + "=", expected_block)
        self.assertNotIn("FT_HAS_FILE_IOCTL_COMPAT", actual)

    def test_directory_raw_guard_and_nfs_bundle_and_external_names(self):
        lists = run_stage(
            'printf "%s\n" "${TRAMMEL_BUNDLE_SOURCES[@]}" --headers-- "${TRAMMEL_FLATTEN_HEADERS[@]}"'
        )
        source_list, header_list = lists.split("--headers--\n")
        sources, headers = source_list.splitlines(), header_list.splitlines()
        self.assertEqual(sources.count("src/guards/directory.c"), 1)
        self.assertEqual(headers.count("include/guards/directory.h"), 1)
        self.assertLess(headers.index("include/common.h"), headers.index("include/guards/directory.h"))
        self.assertEqual(sources.count("src/guards/raw_guard.c"), 1)
        self.assertEqual(headers.count("include/guards/raw_guard.h"), 1)
        self.assertLess(headers.index("include/uapi/trammel_dev.h"), headers.index("include/guards/raw_guard.h"))
        self.assertLess(headers.index("include/uapi/trammel_genl.h"), headers.index("include/hooks/hook_util.h"))
        self.assertEqual(sources.count("src/guards/nfs_mount.c"), 1)
        self.assertEqual(headers.count("include/guards/nfs_mount.h"), 1)
        self.assertLess(headers.index("include/kernel_compat.h"), headers.index("include/guards/nfs_mount.h"))
        self.assertLess(headers.index("include/guards/nfs_mount.h"), headers.index("include/common.h"))
        source, stage = self.work / "source", self.work / "stage"
        source.mkdir()
        stage.mkdir()
        for name in sources:
            target = source / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text("", encoding="utf-8")
        for name in headers:
            guard = "FIXTURE_" + re.sub(r"[^A-Za-z0-9]", "_", name).upper()
            target = source / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(f"#ifndef {guard}\n#define {guard}\n\n#endif\n", encoding="utf-8")
        all_external = (*PROBES, *API_PROBES, *GENL_PROBES, *AUDIT_PROBES, *BUILD_OPTION_PROBES, DIRECTORY_PROBE)
        config = "".join(
            f'#ifndef FT_{name}\n#define FT_{name} ""\n#endif\n' for name in OVERRIDES
        ) + "".join(f"#ifndef {name}\n#define {name} 0\n#endif\n" for name in all_external)
        (source / "include/config.h").write_text(
            "#ifndef FIXTURE_CONFIG_H\n#define FIXTURE_CONFIG_H\n" + config + "#endif\n", encoding="utf-8",
        )
        (source / "include/guards/directory.h").write_text(
            '#ifndef FIXTURE_DIRECTORY_H\n#define FIXTURE_DIRECTORY_H\n#include "common.h"\nint directory_fixture(void);\n#endif\n', encoding="utf-8",
        )
        (source / "src/guards/directory.c").write_text(
            '#include "directory.h"\nint directory_fixture(void) {\n#if FT_LSM_HAS_DIRECTORY_TOPOLOGY\nreturn 1;\n#else\nreturn 0;\n#endif\n}\n', encoding="utf-8",
        )
        (source / "include/guards/raw_guard.h").write_text(
            '#ifndef FIXTURE_RAW_GUARD_H\n#define FIXTURE_RAW_GUARD_H\n#include "trammel_dev.h"\n'
            'int raw_guard_fixture(struct file *file, dev_t dev);\n#endif\n', encoding="utf-8",
        )
        body = '#include "raw_guard.h"\n'
        body += "struct fixture_ref { refcount_t refs; };\n"
        body += "".join(f"static const char *pin_{name.lower()} = FT_{name};\n" for name in OVERRIDES)
        for index, name in enumerate((*PROBES, *API_PROBES, *GENL_PROBES, *AUDIT_PROBES, *BUILD_OPTION_PROBES)):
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
        (source / "src/guards/raw_guard.c").write_text(body, encoding="utf-8")
        (source / "include/guards/nfs_mount.h").write_text(
            '#ifndef FIXTURE_NFS_MOUNT_H\n#define FIXTURE_NFS_MOUNT_H\n#include "kernel_compat.h"\n'
            'int nfs_mount_fixture(void);\n#endif\n', encoding="utf-8",
        )
        (source / "src/guards/nfs_mount.c").write_text(
            '#include "nfs_mount.h"\nint nfs_mount_fixture(void) { return 1; }\n', encoding="utf-8",
        )
        (source / "include/hooks/hook_util.h").write_text(
            '#ifndef FIXTURE_HOOK_UTIL_H\n#define FIXTURE_HOOK_UTIL_H\n#include "trammel_genl.h"\n#endif\n',
            encoding="utf-8",
        )
        (source / "Makefile").write_text("# fixture production Makefile\n", encoding="utf-8")
        (source / "dkms.conf.in").write_text('PACKAGE_VERSION="@MODULE_VERSION@"\n', encoding="utf-8")
        dkms_script = b'#!/bin/sh\n# Fingerprints belong to target DKMS build time.\nexit 0\n'
        (source / "dkms-make.sh").write_bytes(dkms_script)
        (source / "ignored.mod.c").write_text("not a production source", encoding="utf-8")
        (source / "test").mkdir()
        (source / "test/ignored.c").write_text("not a production source", encoding="utf-8")
        (source / "ci").mkdir()
        (source / "ci/fixdep.c").write_text("int main(void) { return 0; }\n", encoding="utf-8")
        mapping = self.work / "mapping.json"
        run_stage(
            'TRAMMEL_DIR="$1"\nDKMS_STAGE_SOURCE_DIR="$2"\nOBFUSCATION_MAP_PATH="$3"\n'
            'TRAMMEL_OBFUSCATE=1\ncopy_trammel_sources\nobfuscate_trammel_sources\nfinalize_bundled_trammel_layout',
            source, stage, mapping,
        )
        self.assertEqual([path.relative_to(stage).as_posix() for path in stage.rglob("*.c")], ["trammel.c"])
        self.assertEqual(list(stage.rglob("*.h")), [])
        self.assertFalse((stage / "test").exists())
        self.assertFalse((stage / "ci").exists())
        self.assertFalse((stage / "src").exists())
        self.assertFalse((stage / "include").exists())
        self.assertEqual((stage / "dkms-make.sh").read_bytes(), dkms_script)
        if os.name == "posix":
            self.assertEqual((stage / "dkms-make.sh").stat().st_mode & 0o777, 0o755)
        self.assertEqual((stage / "dkms.conf").read_text(), 'PACKAGE_VERSION="9.8.7"\n')
        bundled = (stage / "trammel.c").read_text(encoding="utf-8")
        payload = json.loads(mapping.read_text(encoding="utf-8"))
        self.assertIn("src/guards/directory.c", payload["bundle_sources"])
        self.assertIn("include/guards/directory.h", payload["flattened_headers"])
        self.assertIn("directory_fixture", payload["global"])
        self.assertIn("src/guards/raw_guard.c", payload["bundle_sources"])
        self.assertIn("include/guards/raw_guard.h", payload["flattened_headers"])
        self.assertIn("raw_guard_fixture", payload["global"])
        self.assertIn("src/guards/nfs_mount.c", payload["bundle_sources"])
        self.assertIn("include/guards/nfs_mount.h", payload["flattened_headers"])
        self.assertIn("nfs_mount_fixture", payload["global"])
        self.assertTrue(any(key.endswith("::refs") for key in payload["field_mapping"]))
        for name in (*["FT_" + key for key in OVERRIDES], *all_external):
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

        plain_stage = self.work / "plain-stage"
        run_stage(
            'TRAMMEL_DIR="$1"\nDKMS_STAGE_SOURCE_DIR="$2"\nTRAMMEL_OBFUSCATE=0\n'
            'copy_trammel_sources\nobfuscate_trammel_sources\nfinalize_bundled_trammel_layout',
            source, plain_stage,
        )
        self.assertFalse((plain_stage / "ci").exists())
        for name in ("src/guards/nfs_mount.c", "include/guards/nfs_mount.h"):
            self.assertEqual((plain_stage / name).read_bytes(), (source / name).read_bytes())

    def test_hoisted_macro_values_use_complete_logical_object_definitions(self):
        obfuscator = runpy.run_path(str(ROOT / "tools/obfuscate_trammel.py"))
        values = obfuscator["collect_simple_macro_values"]([
            "#define FIXTURE_GATE \\\r\n",
            " (FT_NFS_MOUNT_\\\r\n",
            "API /* probe */ && \\\r\n",
            " FT_NFS_FTRACE_REGS) // ignored \\\r\n",
            " continuation must remain a comment\r\n",
            "#define FIXTURE_CALL(x) (x)\r\n",
            '#define FIXTURE_TEXT "https://fixture/*literal*/"\r\n',
        ])
        self.assertEqual(" ".join(values["FIXTURE_GATE"].split()),
                         "(FT_NFS_MOUNT_API && FT_NFS_FTRACE_REGS)")
        self.assertNotIn("FIXTURE_CALL", values)
        self.assertEqual(values["FIXTURE_TEXT"], '"https://fixture/*literal*/"')

        # Object-like substitution is textual: extra parentheses would change
        # unparenthesized replacement precedence, and tokens must not merge.
        expand = obfuscator["substitute_condition_expression"]
        self.assertEqual(" ".join(expand("FIXTURE_GATE && 0", {"FIXTURE_GATE": "1 || 0"}, {}).split()),
                         "1 || 0 && 0")
        self.assertEqual(" ".join(expand("FIXTURE_MINUS-1", {"FIXTURE_MINUS": "-"}, {}).split()), "- -1")
        self.assertEqual(expand("defined(FIXTURE_GATE)", values, {}), "defined(FIXTURE_GATE)")

    def test_hoisted_conditions_keep_quoted_and_comment_tokens_opaque(self):
        obfuscator = runpy.run_path(str(ROOT / "tools/obfuscate_trammel.py"))
        expand = obfuscator["substitute_condition_expression"]
        values = dict.fromkeys(("X", "L", "u", "U", "u8", "x58"), "0")
        probe = "FT_NFS_MOUNT_API"
        for prefix in ("", "L", "u", "U", "u8"):
            for quoted in ("'X'", r"'\x58'", r"'\''", '"X"', r'"X\"X\\X"', f'"{probe}"'):
                literal = prefix + quoted
                with self.subTest(literal=literal):
                    self.assertEqual(expand(literal, values, {}), literal)
                with self.subTest(alias=literal):
                    aliases = dict(values, FIXTURE_CHAR=literal, FIXTURE_ALIAS="FIXTURE_CHAR")
                    self.assertEqual(expand("FIXTURE_ALIAS", aliases, {}).strip(), literal)
        for comment in (f"/* X {probe} */", f"/* X\n{probe} */", f"// X {probe}\n"):
            with self.subTest(comment=comment):
                result = expand(f"X {comment} + X", values, {})
                self.assertIn(comment, result)
                self.assertEqual(result.replace(comment, "").split(), ["0", "+", "0"])
        for condition in ("defined(X)", "defined X"):
            self.assertEqual(expand(condition, values, {}), condition)
        self.assertEqual(" ".join(expand("X || 1 && X", values, {}).split()), "0 || 1 && 0")

    def test_hoisted_defined_operands_keep_comment_trivia_opaque(self):
        obfuscator = runpy.run_path(str(ROOT / "tools/obfuscate_trammel.py"))
        expand = obfuscator["substitute_condition_expression"]
        forms = ("defined(/* note */ {name})", "defined/**/({name})",
                 "defined /* note */ {name}", "defined({name} /* note */)",
                 "defined/**/{name}", "defined /* before */ ( /* operand */ {name} /* after */ )")
        for name in ("X", "FT_NFS_MOUNT_API"):
            for form in forms:
                condition = form.format(name=name)
                for value in ("0", "1"):
                    with self.subTest(condition=condition, value=value):
                        values = {name: value, "FIXTURE_GATE": condition, "FIXTURE_ALIAS": "FIXTURE_GATE"}
                        self.assertEqual(expand(condition, values, {}), condition)
                        self.assertEqual(expand("FIXTURE_ALIAS", values, {}).strip(), condition)
                        self.assertEqual(expand("FIXTURE_ALIAS", values, {"FIXTURE_GATE": condition}).strip(),
                                         f"({condition})")
                with self.subTest(condition=condition, undefined=True):
                    self.assertEqual(expand(condition, {}, {}), condition)

    def test_hoisted_commented_defined_guards_match_real_compiler(self):
        compiler = shutil.which("cc")
        if not compiler:
            self.skipTest("host C compiler unavailable")
        obfuscator = runpy.run_path(str(ROOT / "tools/obfuscate_trammel.py"))
        forms = ("defined(/* note */ {name})", "defined/**/({name})",
                 "defined /* note */ {name}", "defined({name} /* note */)",
                 "defined /* before */ ( /* operand */ {name} /* after */ )")
        for name in ("X", "FT_NFS_MOUNT_API"):
            for form in forms:
                condition = form.format(name=name)
                for mode, value in (("local", 0), ("local", 1), ("external", 0),
                                    ("external", 1), ("undefined", None)):
                    definitions = f"#define {name} {value}\n" if mode == "local" else ""
                    flags = [compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wundef", "-I", str(self.work)]
                    if mode == "external":
                        flags.append(f"-D{name}={value}")
                    present = value is not None
                    for alias in (False, True):
                        with self.subTest(condition=condition, mode=mode, value=value, alias=alias):
                            gates = (f"#if {condition}\n#define FIXTURE_GATE 1\n#else\n"
                                     "#define FIXTURE_GATE 0\n#endif\n#define FIXTURE_ALIAS FIXTURE_GATE\n") if alias else ""
                            guard = "FIXTURE_ALIAS" if alias else condition
                            source = (definitions + gates + f"#if {guard}\n#include <fixture_defined.h>\n"
                                      "#else\n#include <fixture_undefined.h>\n#endif\n")
                            values = obfuscator["collect_simple_macro_values"](source.splitlines(keepends=True))
                            booleans = obfuscator["collect_boolean_macro_conditions"](source.splitlines(keepends=True))
                            includes, _ = obfuscator["extract_top_includes"](source, values, booleans)
                            # Existence, not numeric truth: even X=0 selects the
                            # defined header. The disabled header does not exist.
                            for header, selected in (("fixture_defined.h", present),
                                                     ("fixture_undefined.h", not present)):
                                path = self.work / header
                                if selected:
                                    path.write_text(f"enum {{ FIXTURE_DEFINED = {int(present)} }};\n", encoding="utf-8")
                                elif path.exists():
                                    path.unlink()
                            check = f'_Static_assert(FIXTURE_DEFINED == {int(present)}, "macro existence");\n'
                            original = self.work / "original-defined.c"
                            generated = self.work / "hoisted-defined.c"
                            original.write_text(source + check, encoding="utf-8")
                            # Keep the macro environment identical around both
                            # include lists to isolate condition substitution.
                            generated.write_text(definitions + "".join(includes) + check, encoding="utf-8")
                            preprocessed = []
                            for path in (original, generated):
                                result = subprocess.run(
                                    [*flags, "-E", "-P", str(path)],
                                    text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                )
                                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                                preprocessed.append(result.stdout)
                                result = subprocess.run(
                                    [*flags, "-fsyntax-only", str(path)],
                                    text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                )
                                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                            self.assertEqual(*preprocessed)

    def test_hoisted_character_constant_guards_compile_without_macro_corruption(self):
        compiler = shutil.which("cc")
        if not compiler:
            self.skipTest("host C compiler unavailable")
        obfuscator = runpy.run_path(str(ROOT / "tools/obfuscate_trammel.py"))
        source = (
            "#define X 0\n#define FIXTURE_CHAR 'X'\n#define FIXTURE_ALIAS FIXTURE_CHAR\n"
            "#if 'X' == 88 /* X must stay a character constant */\n"
            "#include <fixture_direct.h>\n#endif\n"
            "#if FIXTURE_ALIAS == 88\n#include <fixture_alias.h>\n#endif\n"
            "#if 'X' == 0\n#include <fixture_disabled.h>\n#endif\n"
        )
        values = obfuscator["collect_simple_macro_values"](source.splitlines(keepends=True))
        includes, _ = obfuscator["extract_top_includes"](source, values, {})
        generated = self.work / "quoted-guard.c"
        generated.write_text(
            "".join(includes)
            + "int main(void) { return FIXTURE_DIRECT_READY + FIXTURE_ALIAS_READY != 10; }\n",
            encoding="utf-8",
        )
        # These headers must be selected before local macro definitions; the
        # disabled header deliberately does not exist.
        for name, constant, value in (("fixture_direct.h", "FIXTURE_DIRECT_READY", 7),
                                      ("fixture_alias.h", "FIXTURE_ALIAS_READY", 3)):
            (self.work / name).write_text(f"enum {{ {constant} = {value} }};\n", encoding="utf-8")
        flags = [compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wundef", "-I", str(self.work)]
        preprocessed = subprocess.run(
            [*flags, "-E", "-P", str(generated)],
            text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        self.assertEqual(preprocessed.returncode, 0, preprocessed.stdout + preprocessed.stderr)
        for constant in ("FIXTURE_DIRECT_READY", "FIXTURE_ALIAS_READY"):
            self.assertIn(f"enum {{ {constant}", preprocessed.stdout)
        binary = self.work / "quoted-guard"
        result = subprocess.run(
            [*flags, str(generated), "-o", str(binary)],
            text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        subprocess.run([str(binary)], check=True)

    def test_multiline_nfs_include_guard_preserves_probe_semantics(self):
        compiler = shutil.which("cc")
        if not compiler:
            self.skipTest("host C compiler unavailable")
        lists = run_stage(
            'printf "%s\n" "${TRAMMEL_BUNDLE_SOURCES[@]}" --headers-- "${TRAMMEL_FLATTEN_HEADERS[@]}"'
        )
        source_list, header_list = lists.split("--headers--\n")
        source, stage = self.work / "source", self.work / "stage"
        source.mkdir()
        for name in source_list.splitlines():
            target = source / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text("", encoding="utf-8")
        for name in header_list.splitlines():
            guard = "FIXTURE_" + re.sub(r"[^A-Za-z0-9]", "_", name).upper()
            target = source / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(f"#ifndef {guard}\n#define {guard}\n#endif\n", encoding="utf-8")
        defaults = "".join(f"#ifndef {name}\n#define {name} 0\n#endif\n"
                           for name in (DIRECTORY_PROBE, *NFS_PROBES))
        # Match kernel_compat.h's real object-like NFS expression, including
        # its physical continuation lines, rather than a one-line stand-in.
        (source / "include/kernel_compat.h").write_text(
            "#ifndef FIXTURE_KERNEL_COMPAT_H\n#define FIXTURE_KERNEL_COMPAT_H\n" + defaults
            + "#define FT_NFS_SINGLE_MOUNT_BUILD                                      \\\n"
              "\t(FT_LSM_HAS_DIRECTORY_TOPOLOGY && FT_LSM_HAS_NFS_MOUNT_OPTS && \\\n"
              "\t FT_NFS_MOUNT_API && (FT_NFS_FTRACE_REGS || FT_NFS_FTRACE_PTREGS))\n"
              "#define FIXTURE_NFS_ALIAS (FT_NFS_SINGLE_MOUNT_BUILD)\n#endif\n",
            encoding="utf-8",
        )
        (source / "src/guards/nfs_mount.c").write_text(
            '#include "kernel_compat.h"\n#if FT_NFS_SINGLE_MOUNT_BUILD\n'
            '#include <fixture_nfs.h>\nstatic int nfs_value = FIXTURE_NFS_READY;\n'
            '#else\nstatic int nfs_value = 0;\n#endif\n'
            '#if FIXTURE_NFS_ALIAS && defined(FT_NFS_MOUNT_API)\n'
            '#include <fixture_nfs_probe.h>\n#endif\n'
            'int nfs_mount_fixture(void) {\n#if FT_NFS_SINGLE_MOUNT_BUILD\n'
            'return nfs_value + FIXTURE_NFS_PROBE_READY;\n#else\nreturn nfs_value;\n#endif\n}\n',
            encoding="utf-8",
        )
        (source / "Makefile").write_text("# fixture production Makefile\n", encoding="utf-8")
        (source / "dkms.conf.in").write_text('PACKAGE_VERSION="@MODULE_VERSION@"\n', encoding="utf-8")
        mapping = self.work / "mapping.json"
        run_stage(
            'TRAMMEL_DIR="$1"\nDKMS_STAGE_SOURCE_DIR="$2"\nOBFUSCATION_MAP_PATH="$3"\n'
            'TRAMMEL_OBFUSCATE=1\ncopy_trammel_sources\nobfuscate_trammel_sources\nfinalize_bundled_trammel_layout',
            source, stage, mapping,
        )
        payload = json.loads(mapping.read_text(encoding="utf-8"))
        bundled = (stage / "trammel.c").read_text(encoding="utf-8")
        self.assertNotRegex(bundled, r"(?m)^\s*#(?:if|elif)\s*\\\s*$")
        self.assertNotIn("FT_NFS_SINGLE_MOUNT_BUILD", "".join(payload["top_includes"]))
        self.assertNotIn("FIXTURE_NFS_ALIAS", "".join(payload["top_includes"]))
        for name in (DIRECTORY_PROBE, *NFS_PROBES):
            self.assertNotIn(name, payload["macro_mapping"])
        includes = self.work / "include"
        includes.mkdir()
        enabled_regs = dict.fromkeys((DIRECTORY_PROBE, *NFS_PROBES), 1)
        enabled_regs["FT_NFS_FTRACE_PTREGS"] = 0
        enabled_ptregs = dict(enabled_regs, FT_NFS_FTRACE_REGS=0, FT_NFS_FTRACE_PTREGS=1)
        cases = [("defaults", {}), ("external-regs", enabled_regs), ("external-ptregs", enabled_ptregs)]
        for name in (DIRECTORY_PROBE, *NFS_PROBES[:3]):
            cases.append(("missing-" + name, {key: value for key, value in enabled_regs.items() if key != name}))
            cases.append(("disabled-" + name, dict(enabled_regs, **{name: 0})))
        for label, probes in cases:
            enabled = bool(probes.get(DIRECTORY_PROBE) and probes.get(NFS_PROBES[0])
                           and probes.get(NFS_PROBES[1])
                           and (probes.get(NFS_PROBES[2]) or probes.get(NFS_PROBES[3])))
            with self.subTest(case=label):
                # Missing headers make any accidental unconditional/disabled
                # include fail; enabled headers prove external probes survive.
                for name, constant, value in (("fixture_nfs.h", "FIXTURE_NFS_READY", 7),
                                              ("fixture_nfs_probe.h", "FIXTURE_NFS_PROBE_READY", 3)):
                    header = includes / name
                    if enabled:
                        header.write_text(f"enum {{ {constant} = {value} }};\n", encoding="utf-8")
                    elif header.exists():
                        header.unlink()
                flags = [compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wundef", "-I", str(includes),
                         *[f"-D{name}={value}" for name, value in probes.items()]]
                preprocessed = subprocess.run(
                    [*flags, "-E", "-P", str(stage / "trammel.c")],
                    text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                )
                self.assertEqual(preprocessed.returncode, 0, preprocessed.stdout + preprocessed.stderr)
                self.assertEqual("FIXTURE_NFS_READY" in preprocessed.stdout, enabled)
                entry = self.work / "main.c"
                symbol = payload["global"]["nfs_mount_fixture"]
                entry.write_text(f"int {symbol}(void); int main(void) {{ return {symbol}() != {10 if enabled else 0}; }}",
                                 encoding="utf-8")
                binary = self.work / "check"
                result = subprocess.run(
                    [*flags, str(stage / "trammel.c"), str(entry), "-o", str(binary)],
                    text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                subprocess.run([str(binary)], check=True)

    def test_nfs_guard_sources_are_required_for_bundling(self):
        lists = run_stage(
            'printf "%s\n" "${TRAMMEL_BUNDLE_SOURCES[@]}" --headers-- "${TRAMMEL_FLATTEN_HEADERS[@]}"'
        )
        source_list, header_list = lists.split("--headers--\n")
        source, stage = self.work / "source", self.work / "stage"
        source.mkdir()
        for name in source_list.splitlines():
            target = source / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text("", encoding="utf-8")
        for name in header_list.splitlines():
            target = source / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text("", encoding="utf-8")
        (source / "dkms.conf.in").write_text('PACKAGE_VERSION="@MODULE_VERSION@"\n', encoding="utf-8")
        for missing in ("src/guards/nfs_mount.c", "include/guards/nfs_mount.h"):
            with self.subTest(missing=missing):
                shutil.rmtree(stage, ignore_errors=True)
                (source / missing).unlink()
                with self.assertRaises(subprocess.CalledProcessError) as error:
                    run_stage(
                        'TRAMMEL_DIR="$1"\nDKMS_STAGE_SOURCE_DIR="$2"\nOBFUSCATION_MAP_PATH="$3"\n'
                        'TRAMMEL_OBFUSCATE=1\ncopy_trammel_sources\nobfuscate_trammel_sources',
                        source, stage, self.work / "mapping.json",
                    )
                self.assertIn(missing, error.exception.stderr)
                (source / missing).write_text("", encoding="utf-8")

    def test_runtime_library_search_contract(self):
        staging = (ROOT / "tools/lib/pkg_stage.sh").read_text(encoding="utf-8")
        self.assertIn('env -u LD_LIBRARY_PATH ldd "${file}"', staging)
        self.assertIn('local cmd=("${PYTHON}" "${OBFUSCATE_SCRIPT}"', staging)
        self.assertIn('for pattern in "${VENDOR_RUNTIME_PATTERNS[@]}"', staging)
        rpm_builder = (ROOT / "tools/build_rpm.sh").read_text(encoding="utf-8")
        self.assertIn('for pattern in "${VENDOR_RUNTIME_PATTERNS[@]}"', rpm_builder)
        self.assertIn('audit_args+=(--dlopen-root "${APP_DIR}/lib/${path##*/}")', rpm_builder)
        deb_builder = (ROOT / "tools/build_deb.sh").read_text(encoding="utf-8")
        self.assertIn('rewrite_staged_elf_rpaths "${STAGE_DIR}"', deb_builder)
        self.assertIn('rewrite_staged_elf_rpaths "${STAGE_DIR}"', rpm_builder)
        dvagent_directives = [
            line.strip()
            for line in (ROOT / "packaging/dvagent.service").read_text(encoding="utf-8").splitlines()
            if line.strip() and not line.lstrip().startswith("#")
        ]
        for line in dvagent_directives:
            self.assertNotIn("LD_LIBRARY_PATH", line)
        self.assertIn("Environment=LD_LIBRARY_PATH=/opt/datasafebox-cmd-cli/lib",
                      (ROOT / "packaging/dvweb.service").read_text(encoding="utf-8"))
        if os.name == "posix":
            staged_root = self.work / "umask-root"
            staged_root.mkdir()
            stage_dir = run_stage(
                'ROOT_DIR="$1"\numask 0002\nprepare_stage_tree\nprintf "%s\n" "${STAGE_DIR}"',
                staged_root,
            ).strip()
            for rel in ("opt", "opt/datasafebox-cmd-cli", "opt/datasafebox-cmd-cli/bin"):
                self.assertEqual((Path(stage_dir) / rel).stat().st_mode & 0o777, 0o755)
        wrapper = self.work / "dv"
        run_stage('STAGED_WRAPPER_PATH="$1"\nwrite_cli_wrapper', wrapper)
        self.assertIn('export LD_LIBRARY_PATH="${APP_ROOT}/lib', wrapper.read_text(encoding="utf-8"))
        prefix = self.work / "grpc-prefix"
        (prefix / "lib").mkdir(parents=True)
        output = run_stage('GRPC_EL8_PREFIX="$1"\ninit_lib_search_dirs\nprintf "%s\\n" "${DSCC_LIB_SEARCH_DIRS[@]}"', prefix)
        self.assertIn(prefix.as_posix() + "/lib", output.splitlines())

    def test_sdk_abi8_guard_checks_headers_and_linked_library_on_reconfigure(self):
        cmake, cxx = shutil.which("cmake"), shutil.which("c++")
        if not cmake or not cxx:
            self.skipTest("cmake and C++ compiler required")
        source = self.work / "sdk-guard-source"
        headers = self.work / "sdk-headers" / "dscc/core/kernel"
        source.mkdir()
        headers.mkdir(parents=True)
        (headers / "trammel_client.h").write_text(
            "namespace dscc { class Notification {}; namespace kernel { "
            "class TrammelClient { public: virtual bool CheckDirectoryMounts(int, Notification&); }; }}\n",
            encoding="utf-8")
        dev_header = headers / "trammel_dev.h"
        good_header = (
            "#include <sys/ioctl.h>\n"
            "#define TRAMMEL_ABI_NFS_SINGLE_MOUNT 8\n"
            "#define TRAMMEL_ABI_VERSION TRAMMEL_ABI_NFS_SINGLE_MOUNT\n"
            "#define TRAMMEL_STATUS_NFS_SINGLE_MOUNT (1u << 7)\n"
            "#define TRAMMEL_STATUS_NFS_MOUNT_QUERY (1u << 8)\n"
            "#define TRAMMEL_IOCTL_CHECK_DIRECTORY_MOUNTS _IOW('T', 16, int)\n"
        )
        dev_header.write_text(good_header, encoding="utf-8")
        implementation = self.work / "sdk.cc"
        implementation.write_text(
            '#include "dscc/core/kernel/trammel_client.h"\n'
            'bool dscc::kernel::TrammelClient::CheckDirectoryMounts(int, dscc::Notification&) { return false; }\n',
            encoding="utf-8")
        good, old = self.work / "libgood.so", self.work / "libold.so"
        subprocess.run([cxx, "-shared", "-fPIC", "-I", str(headers.parents[2]),
                        str(implementation), "-o", str(good)], check=True, capture_output=True)
        implementation.write_text('int old_sdk() { return 0; }\n', encoding="utf-8")
        subprocess.run([cxx, "-shared", "-fPIC", str(implementation), "-o", str(old)],
                       check=True, capture_output=True)
        (source / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.14)\nproject(guard LANGUAGES CXX)\n'
            'add_library(Qt5::Core INTERFACE IMPORTED)\n'
            f'include("{(ROOT / "tools/check_dscc_sdk.cmake").as_posix()}")\n'
            'check_dscc_sdk_abi8()\n', encoding="utf-8")
        build = self.work / "sdk-guard-build"

        def configure(library):
            return subprocess.run(
                [cmake, "-S", str(source), "-B", str(build),
                 "-DCMAKE_CXX_FLAGS=-O2", "-DDSCC_INCLUDE_DIR=" + str(headers.parents[2]),
                 "-DDSCC_CORE_LIBRARY=" + str(library)],
                text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

        result = configure(good)
        self.assertEqual(result.returncode, 0, result.stdout)
        mixed = configure(old)
        self.assertNotEqual(mixed.returncode, 0, mixed.stdout)
        self.assertIn("TRAMMEL_ABI_NFS_SINGLE_MOUNT", mixed.stdout)
        self.assertIn("ABI 8", mixed.stdout)
        result = configure(good)
        self.assertEqual(result.returncode, 0, result.stdout)
        dev_header.write_text(
            good_header.replace("#define TRAMMEL_ABI_NFS_SINGLE_MOUNT 8\n", "")
            .replace("TRAMMEL_ABI_NFS_SINGLE_MOUNT", "8"),
            encoding="utf-8",
        )
        self.assertNotEqual(configure(good).returncode, 0)
        dev_header.write_text(
            good_header.replace("TRAMMEL_ABI_VERSION TRAMMEL_ABI_NFS_SINGLE_MOUNT", "TRAMMEL_ABI_VERSION 7"),
            encoding="utf-8",
        )
        self.assertNotEqual(configure(good).returncode, 0)

    def test_build_passes_external_trammel_header_directory_to_cmake(self):
        mock_root = self.work / "cli source"
        mock_bin = self.work / "mock-bin"
        mock_root.mkdir()
        mock_bin.mkdir()
        trammel = self.work / "external-trammel"
        (trammel / "include/uapi").mkdir(parents=True)
        (trammel / "include/uapi/trammel_genl.h").write_text("/* shared header fixture */\n", encoding="utf-8")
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

    def test_macro_referenced_struct_fields_are_pinned(self):
        compiler = shutil.which("cc")
        if not compiler:
            self.skipTest("host C compiler unavailable")
        source = self.work / "macro-fields"
        source.mkdir()
        (source / "slot.h").write_text(
            "#ifndef FIXTURE_SLOT_H\n#define FIXTURE_SLOT_H\n"
            "struct fixture_slot { int macro_val; int macro_init; int plain_field; };\n"
            "#endif\n",
            encoding="utf-8",
        )
        (source / "slot.c").write_text(
            '#include "slot.h"\n'
            "#define MAKE_SLOT(a, b) { .macro_val = (a), .macro_init = (b) }\n"
            "#define READ_SLOT(idx) (slots[(idx)].macro_val + (&slots[(idx)])->macro_init)\n"
            "static struct fixture_slot slots[1] = { MAKE_SLOT(4, 5) };\n"
            "int read_fixture_slot(void) { slots[0].plain_field = 1; return READ_SLOT(0) + slots[0].plain_field; }\n",
            encoding="utf-8",
        )
        mapping = self.work / "macro-fields.json"
        subprocess.run(
            [sys.executable, "-I", str(ROOT / "tools/obfuscate_trammel.py"),
             "--src-dir", str(source), "--map-path", str(mapping)],
            check=True, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        payload = json.loads(mapping.read_text(encoding="utf-8"))
        fmap = payload["field_mapping"]
        self.assertFalse(any(k.endswith("::macro_val") for k in fmap))
        self.assertFalse(any(k.endswith("::macro_init") for k in fmap))
        self.assertTrue(any(k.endswith("::plain_field") for k in fmap))
        symbol = payload["global"]["read_fixture_slot"]
        entry = self.work / "macro-fields-main.c"
        entry.write_text(f"int {symbol}(void); int main(void) {{ return {symbol}() != 10; }}\n", encoding="utf-8")
        binary = self.work / "macro-fields-bin"
        result = subprocess.run(
            [compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
             str(source / "trammel.c"), str(entry), "-o", str(binary)],
            text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        subprocess.run([str(binary)], check=True)

    def test_nfs_readiness_abi_survives_obfuscation(self):
        header = KERNEL_SOURCE / "include/uapi/trammel_dev.h"
        if not header.is_file():
            self.skipTest("kernel source checkout unavailable")
        compiler = shutil.which("cc")
        if not compiler or sys.platform != "linux":
            self.skipTest("Linux host C compiler required for the ioctl ABI fixture")
        source = self.work / "source"
        (source / "include/uapi").mkdir(parents=True)
        (source / "src").mkdir(parents=True)
        staged_header = source / "include/uapi/trammel_dev.h"
        shutil.copy2(header, staged_header)
        fixture = source / "src/abi_fixture.c"
        fixture.write_text('''#include <stddef.h>
#include "trammel_dev.h"
_Static_assert(TRAMMEL_ABI_METADATA_EXEMPT == 4, "metadata-exempt milestone (ABI 4)");
_Static_assert(TRAMMEL_ABI_RAW_DM_GATE == 5, "raw-DM gate milestone (ABI 5)");
_Static_assert(TRAMMEL_ABI_DIRECTORY_ACCESS == 6, "directory-access milestone (ABI 6)");
_Static_assert(TRAMMEL_ABI_NFS_SINGLE_MOUNT == 8, "NFS single-mount milestone (ABI 8)");
_Static_assert(TRAMMEL_ABI_VERSION == TRAMMEL_ABI_NFS_SINGLE_MOUNT, "current ABI matches NFS single-mount");
_Static_assert(TRAMMEL_STATUS_NFS_SINGLE_MOUNT == (1u << 7), "strict NFS bit");
_Static_assert(TRAMMEL_STATUS_NFS_MOUNT_QUERY == (1u << 8), "pinned-fd query bit");
_Static_assert(TRAMMEL_STATUS_DIRECTORY_ACCESS == (1u << 5), "directory-access bit (ABI 6)");
_Static_assert(TRAMMEL_STATUS_DIRECTORY_QUERY == (1u << 6), "directory-query bit (ABI 6)");
_Static_assert(sizeof(struct trammel_ioctl_status) == 32, "status layout");
_Static_assert(TRAMMEL_IOCTL_GET_STATUS == 0x80207409UL, "status command unchanged");
_Static_assert(TRAMMEL_IOCTL_ADD_DOMAIN_DIRECTORY == 0x5010740eUL, "local add unchanged");
_Static_assert(TRAMMEL_IOCTL_QUERY_DOMAIN_DIRECTORY == 0x5010740fUL, "local query unchanged");
_Static_assert(sizeof(struct trammel_ioctl_check_directory_mounts) == 32, "query size");
_Static_assert(offsetof(struct trammel_ioctl_check_directory_mounts, directory_fd) == 0, "fd");
_Static_assert(offsetof(struct trammel_ioctl_check_directory_mounts, flags) == 4, "flags");
_Static_assert(offsetof(struct trammel_ioctl_check_directory_mounts, reserved) == 8, "reserved");
_Static_assert(TRAMMEL_IOCTL_CHECK_DIRECTORY_MOUNTS == 0x40207410UL, "command 16");
int nfs_readiness_fixture(void) {
    struct trammel_ioctl_check_directory_mounts request = {
        .directory_fd = -1, .flags = 0, .reserved = { 0 }
    };
    return request.directory_fd != -1 || request.flags || request.reserved[5];
}
''', encoding="utf-8")
        mapping = self.work / "mapping.json"
        symbol = "nfs_readiness_fixture"
        # Compile the real public header before and after flattening/renaming.
        for obfuscated in (False, True):
            with self.subTest(obfuscated=obfuscated):
                if obfuscated:
                    subprocess.run(
                        [sys.executable, "-I", str(ROOT / "tools/obfuscate_trammel.py"),
                         "--src-dir", str(source), "--map-path", str(mapping)],
                        check=True, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                    )
                    payload = json.loads(mapping.read_text(encoding="utf-8"))
                    symbol = payload["global"][symbol]
                    fixture = source / "trammel.c"
                    self.assertFalse(staged_header.exists())
                entry = self.work / "main.c"
                entry.write_text(
                    f"int {symbol}(void); int main(void) {{ return {symbol}(); }}",
                    encoding="utf-8",
                )
                binary = self.work / "check"
                include_flags = [] if obfuscated else ["-I", str(source / "include/uapi")]
                result = subprocess.run(
                    [compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", *include_flags,
                     str(fixture), str(entry), "-o", str(binary)],
                    text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                subprocess.run([str(binary)], check=True)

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
        config = source / "config.h"
        nfs_defaults = "".join(f"#ifndef {name}\n#define {name} 0\n#endif\n" for name in NFS_PROBES)
        nfs_gate = ("#define FT_NFS_SINGLE_MOUNT_BUILD \\\n"
                    "\t(FT_LSM_HAS_DIRECTORY_TOPOLOGY && FT_LSM_HAS_NFS_MOUNT_OPTS && \\\n"
                    "\t FT_NFS_MOUNT_API && (FT_NFS_FTRACE_REGS || FT_NFS_FTRACE_PTREGS))\n")
        config.write_text(config.read_text().rsplit("#endif", 1)[0] + nfs_defaults + nfs_gate + "#endif\n", encoding="utf-8")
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
        with (source / "directory.c").open("a", encoding="utf-8") as output:
            output.write("#if FT_NFS_SINGLE_MOUNT_BUILD\n#include <fixture_nfs.h>\n#endif\n"
                         "int nfs_mount_fixture(void) {\n#if FT_NFS_SINGLE_MOUNT_BUILD\n"
                         "return FIXTURE_NFS_READY;\n#else\nreturn 0;\n#endif\n}\n")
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
        for enabled, ftrace in ((None, None), (0, None), (1, None),
                                (1, "FT_NFS_FTRACE_REGS"), (1, "FT_NFS_FTRACE_PTREGS")):
            with self.subTest(topology=enabled, nfs_ftrace=ftrace):
                nfs_header = includes / "fixture_nfs.h"
                if ftrace:
                    nfs_header.write_text("#define FIXTURE_NFS_READY 7\n", encoding="utf-8")
                entry = self.work / "main.c"
                entry.write_text(
                    "int " + payload["global"]["setup_fixture"] + "(void);"
                    "int " + payload["global"]["directory_fixture"] + "(void);"
                    "int " + payload["global"]["nfs_mount_fixture"] + "(void);"
                    "int main(void) { return " + payload["global"]["setup_fixture"] + "() != 1 || "
                    + payload["global"]["directory_fixture"] + "() != " + str(5 if enabled else 0) + " || "
                    + payload["global"]["nfs_mount_fixture"] + "() != " + str(7 if ftrace else 0) + "; }",
                    encoding="utf-8",
                )
                binary = self.work / "check"
                result = subprocess.run(
                    [compiler, "-std=c11", "-Wall", "-Werror", "-Wundef", "-I", str(includes),
                     *([] if enabled is None else ["-D" + DIRECTORY_PROBE + "=" + str(enabled)]),
                     *([] if not ftrace else ["-D" + macro + "=" + str(int(macro not in NFS_PROBES[2:] or macro == ftrace)) for macro in NFS_PROBES]),
                     str(source / "trammel.c"),
                     str(entry), "-o", str(binary)],
                    text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                )
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                subprocess.run([str(binary)], check=True)
                if ftrace:
                    nfs_header.unlink()


if __name__ == "__main__":
    unittest.main()
