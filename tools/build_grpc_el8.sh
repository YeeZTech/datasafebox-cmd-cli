#!/usr/bin/env bash
# Native EL8 only. Never installs into /usr or consumes a Focal binary cache.
set -euo pipefail
TOOLS_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PYTHON="${PYTHON:-python3.9}"
CACHE_DIR="${GRPC_EL8_CACHE_DIR:-${TOOLS_DIR}/../.cache/grpc-el8}"
ENV_FILE="${GRPC_EL8_ENV_FILE:-${CACHE_DIR}/env.sh}"
CC="${CC:-gcc}"
CXX="${CXX:-g++}"
export CC CXX
fail() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }
for tool in "${PYTHON}" "${CC}" "${CXX}" cmake git pkg-config readelf rpm; do
  command -v "${tool}" >/dev/null || fail "missing required tool: ${tool}"
done
"${PYTHON}" -I -c 'import sys; assert sys.version_info >= (3, 8), "Python >=3.8 required"'
[[ "$(uname -s)" == Linux ]] || fail 'native Linux EL8 build required'
[[ "$(getconf GNU_LIBC_VERSION)" == 'glibc 2.28' ]] || fail 'glibc 2.28 required'
[[ "$("${CC}" -dumpfullversion -dumpversion)" == 8.* ]] || fail 'native GCC8 required'
[[ "$("${CXX}" -dumpfullversion -dumpversion)" == 8.* ]] || fail 'native G++8 required'
case "$(uname -m)" in
  x86_64) ARCH=x64 ;;
  aarch64) ARCH=arm64 ;;
  *) fail 'only native x86_64/aarch64 are supported' ;;
esac
[[ "$("${CC}" -dumpmachine)" == "$(uname -m)"-* ]] || fail 'cross compiler is not supported'
# No inherited flags/prefixes or an already-installed runtime may contaminate
# the source build. The lock owns all build options and module providers.
unset CFLAGS CXXFLAGS CPPFLAGS LDFLAGS CMAKE_PREFIX_PATH PKG_CONFIG_PATH LD_LIBRARY_PATH
unset CPATH C_INCLUDE_PATH CPLUS_INCLUDE_PATH LIBRARY_PATH CMAKE_TOOLCHAIN_FILE
unset CMAKE_INCLUDE_PATH CMAKE_LIBRARY_PATH PKG_CONFIG_SYSROOT_DIR
export PATH=/usr/local/bin:/usr/bin:/bin
export PKG_CONFIG_LIBDIR=/usr/lib64/pkgconfig:/usr/share/pkgconfig
LOCK="${TOOLS_DIR}/grpc_el8.lock.json"
mapfile -t SOURCE < <("${PYTHON}" -I -c 'import json,sys; x=json.load(open(sys.argv[1])); print(x["repository"]); print(x["tag"]); print(x["commit"])' "${LOCK}")
mapfile -t MODULES < <("${PYTHON}" -I -c 'import json,sys; print("\n".join(json.load(open(sys.argv[1]))["gitlinks"]))' "${LOCK}")
mapfile -t OPTIONS < <("${PYTHON}" -I -c 'import json,sys; print("\n".join(json.load(open(sys.argv[1]))["cmake_options"]))' "${LOCK}")
[[ ${#SOURCE[@]} == 3 && ${#MODULES[@]} == 5 && ${#OPTIONS[@]} -gt 20 ]] || fail 'invalid source lock'
mkdir -p "${CACHE_DIR}"
CACHE_DIR="$(cd "${CACHE_DIR}" && pwd)"
# Include native runtime/devel package versions as well as compiler identity,
# architecture, source lock, build options, script and auditor implementation.
KEY="$({
  printf '%s\n' "${ARCH}" "$(getconf GNU_LIBC_VERSION)" "$(command -v "${CC}")" "$(command -v "${CXX}")"
  "${CC}" --version
  "${CXX}" --version
  "${CC}" -dumpmachine
  cmake --version
  rpm -q glibc glibc-devel gcc gcc-c++ libgcc libstdc++ libstdc++-devel openssl openssl-devel
  sha256sum "${LOCK}" "${BASH_SOURCE[0]}" "${TOOLS_DIR}/check_elf_abi.py"
} | sha256sum | cut -d' ' -f1)"
PREFIX="${CACHE_DIR}/${ARCH}-${KEY}/prefix"
WORK="${CACHE_DIR}/${ARCH}-${KEY}/work"
export GRPC_EL8_PREFIX="${PREFIX}"
export PATH="${PREFIX}/bin:/usr/local/bin:/usr/bin:/bin"
export PKG_CONFIG_PATH="${PREFIX}/lib/pkgconfig"
export CMAKE_PREFIX_PATH="${PREFIX}"
export LD_LIBRARY_PATH="${PREFIX}/lib"

verify_prefix() {
  [[ -x "${PREFIX}/bin/protoc" && -x "${PREFIX}/bin/grpc_cpp_plugin" ]] || fail 'code generators missing'
  [[ "$("${PREFIX}/bin/protoc" --version)" == 'libprotoc 3.21.6' ]] || fail 'wrong protoc version'
  case "$(pkg-config --modversion protobuf)" in
    3.21.6|3.21.6.0) ;;
    *) fail 'wrong protobuf pkg-config version' ;;
  esac
  [[ "$(pkg-config --modversion grpc++)" == 1.51.3 ]] || fail 'wrong grpc++ pkg-config version'
  for pc in protobuf grpc++; do
    [[ "$(pkg-config --variable=pcfiledir "${pc}")" == "${PREFIX}/lib/pkgconfig" ]] || fail "system ${pc} metadata selected"
  done
  [[ "$(command -v protoc)" == "${PREFIX}/bin/protoc" ]] || fail 'system protoc selected'
  [[ "$(command -v grpc_cpp_plugin)" == "${PREFIX}/bin/grpc_cpp_plugin" ]] || fail 'system plugin selected'
  "${PYTHON}" -I "${TOOLS_DIR}/check_elf_abi.py" "${PREFIX}" --arch "${ARCH}" \
    --runtime-lib-dir lib --require-binary bin/protoc --require-binary bin/grpc_cpp_plugin
  # Exercise exactly CLI's pkg-config + find_program consumption contract,
  # including running both code generators and linking the generated stubs.
  local probe
  probe="$(mktemp -d "${CACHE_DIR}/consumer.XXXXXX")"
  cat > "${probe}/smoke.proto" <<'PROTO'
syntax = "proto3";
message Request { string value = 1; }
service Smoke { rpc Call(Request) returns (Request); }
PROTO
  cat > "${probe}/CMakeLists.txt" <<'CMAKE'
cmake_minimum_required(VERSION 3.14)
project(grpc_prefix_probe LANGUAGES CXX)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PROTOBUF REQUIRED IMPORTED_TARGET protobuf)
pkg_check_modules(GRPCPP REQUIRED IMPORTED_TARGET grpc++)
find_program(PROTOC_EXECUTABLE protoc REQUIRED)
find_program(GRPC_CPP_PLUGIN_EXECUTABLE grpc_cpp_plugin REQUIRED)
foreach(tool PROTOC_EXECUTABLE GRPC_CPP_PLUGIN_EXECUTABLE)
  if(NOT "${${tool}}" STREQUAL "$ENV{GRPC_EL8_PREFIX}/bin/protoc" AND NOT "${${tool}}" STREQUAL "$ENV{GRPC_EL8_PREFIX}/bin/grpc_cpp_plugin")
    message(FATAL_ERROR "Codegen outside isolated prefix: ${${tool}}")
  endif()
endforeach()
add_custom_command(OUTPUT smoke.pb.cc smoke.grpc.pb.cc
  COMMAND ${PROTOC_EXECUTABLE} --proto_path=${CMAKE_CURRENT_SOURCE_DIR}
    --cpp_out=${CMAKE_CURRENT_BINARY_DIR} --grpc_out=${CMAKE_CURRENT_BINARY_DIR}
    --plugin=protoc-gen-grpc=${GRPC_CPP_PLUGIN_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/smoke.proto
  DEPENDS smoke.proto)
add_library(smoke SHARED smoke.pb.cc smoke.grpc.pb.cc)
target_link_libraries(smoke PRIVATE PkgConfig::PROTOBUF PkgConfig::GRPCPP)
target_compile_features(smoke PRIVATE cxx_std_14)
CMAKE
  cmake -S "${probe}" -B "${probe}/build"
  cmake --build "${probe}/build" -j "${JOBS:-2}"
  rm -rf "${probe}"
}

if [[ -f "${PREFIX}/.complete" ]]; then
  [[ "$(<"${PREFIX}/.complete")" == "${KEY}" ]] || fail 'cache fingerprint mismatch'
  verify_prefix  # Cache hits are never trusted without ABI/closure checks.
else
  [[ ! -e "${PREFIX}" && ! -e "${WORK}" ]] || fail 'incomplete build exists; use a new cache directory (nothing was deleted)'
  mkdir -p "${WORK}"
  SRC="${WORK}/grpc"
  # This is a new isolated download, never the user's repository/submodules.
  env -u LD_LIBRARY_PATH git clone --depth 1 --single-branch --no-checkout --branch "${SOURCE[1]}" "${SOURCE[0]}" "${SRC}"
  git -C "${SRC}" checkout --detach "${SOURCE[2]}"
  git -C "${SRC}" submodule update --init --recursive --depth 1 -- "${MODULES[@]}"
  "${PYTHON}" -I - "${LOCK}" "${SRC}" <<'PY'
import json, pathlib, subprocess, sys
lock, source = json.load(open(sys.argv[1])), pathlib.Path(sys.argv[2])
def git(where, *args):
    return subprocess.check_output(['git', '-C', str(where), *args], text=True).strip()
if git(source, 'rev-parse', 'HEAD') != lock['commit']:
    raise SystemExit('gRPC source commit mismatch')
for name, expected in lock['gitlinks'].items():
    record = git(source, 'ls-tree', 'HEAD', '--', name).split()
    if record[:3] != ['160000', 'commit', expected]:
        raise SystemExit('source gitlink mismatch: ' + name)
    child = source / name
    if git(child, 'rev-parse', 'HEAD') != expected or git(child, 'status', '--porcelain'):
        raise SystemExit('dirty/mismatched source: ' + name)
    status = subprocess.check_output(['git', '-C', str(child), 'submodule', 'status', '--recursive'], text=True)
    if any(line and line[0] != ' ' for line in status.splitlines()):
        raise SystemExit('missing/mismatched recursive gitlink: ' + name)
    # git's recursive status compares each child to its immediate parent.
    if git(child, 'submodule', 'foreach', '--quiet', '--recursive', 'test -z "$(git status --porcelain)"'):
        raise SystemExit('dirty recursive source: ' + name)
if git(source, 'status', '--porcelain', '--untracked-files=no'):
    raise SystemExit('dirty gRPC source tree')
PY
  # OpenSSL is EL8's native 1.1 package provider, not BoringSSL or an old
  # protobuf package. Bundle these non-base runtime libs for cache auditing.
  cmake -S "${SRC}" -B "${WORK}/build" "${OPTIONS[@]}" -DCMAKE_INSTALL_PREFIX="${PREFIX}"
  cmake --build "${WORK}/build" -j "${JOBS:-2}"
  cmake --install "${WORK}/build"
  for lib in libssl.so.1.1 libcrypto.so.1.1; do
    install -m 0644 "/usr/lib64/${lib}" "${PREFIX}/lib/${lib}"
  done
  verify_prefix
  printf '%s\n' "${KEY}" > "${PREFIX}/.complete"
fi
mkdir -p "$(dirname "${ENV_FILE}")"
{
  printf 'export GRPC_EL8_PREFIX=%q\n' "${PREFIX}"
  printf 'export PATH=%q\n' "${PREFIX}/bin:/usr/local/bin:/usr/bin:/bin"
  printf 'export PKG_CONFIG_PATH=%q\n' "${PREFIX}/lib/pkgconfig"
  printf 'export PKG_CONFIG_LIBDIR=%q\n' /usr/lib64/pkgconfig:/usr/share/pkgconfig
  printf 'export CMAKE_PREFIX_PATH=%q\n' "${PREFIX}"
  printf 'export LD_LIBRARY_PATH=%q\n' "${PREFIX}/lib"
} > "${ENV_FILE}"
printf 'Verified gRPC EL8 prefix: %s\nSource this environment: %s\n' "${PREFIX}" "${ENV_FILE}"
