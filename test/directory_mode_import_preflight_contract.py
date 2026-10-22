#!/usr/bin/env python3
"""Exercise the production import preflight/unique planner with temporary paths.

Root identity, locality and mount probes are mocks; canonical containment uses
Core source. No SDK, cryptography, real instance, disk or mount is exercised.
"""
import pathlib
import shlex
import subprocess
import sys
import tempfile

repo = pathlib.Path(__file__).resolve().parents[1]
core = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else repo.parent / "data-safebox-core"
service = (repo / "src/daemon/dvagent_service.cpp").read_text()
handler = service.split("grpc::Status DvAgentServiceImpl::ImportFile(", 1)[1]
preflight = handler.split("    const auto instance = bridge_.DetailInstance", 1)[1]
preflight = "const auto instance = bridge_.DetailInstance" + preflight.split("    if (gate.code() != 0)", 1)[0]
ops = (core / "dscc/core/ops/op_task_instance.cpp").read_text()
planner = "QString EnsureUniquePath(" + ops.split("QString EnsureUniquePath(", 1)[1].split(
    "std::optional<QString> CalculateSha256File", 1)[0]

harness = r"""
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <iostream>
#include <optional>
#include "dscc/core/interface/user_assets.h"
#include "dscc/core/storage/instance_paths.h"
#define CHECK(x) do { if (!(x)) { std::cerr << "failed line " << __LINE__ << ": " #x << std::endl; return 1; } } while (false)
namespace storage = dscc::storage;
using Mode = dscc::InstanceStorageMode;
static QString root;
static Mode mode;
static bool active = true, local = true;
namespace dscc::storage {
// Synthetic mount identity only. The filesystem tree is exclusively in /tmp.
bool ResolveMountInfoForPath(const std::string& path, std::string& canonical,
                            std::string& mount, std::string& source) {
  canonical = QFileInfo(QString::fromStdString(path)).canonicalFilePath().toStdString();
  mount = active ? "/mnt/INS" : "/";
  source = active ? "/dev/mapper/dv-INS" : "mock";
  return true;
}
std::string TestRootPathForInstance(const dscc::InstanceInfo& info) {
  return info.storage_mode == Mode::kDirectory || info.storage_mode == Mode::kEncryptedDevice
      ? root.toStdString() : std::string();
}
}
struct Gate {
  int value = 0;
  int code() const { return value; }
  void set_code(int code) { value = code; }
  void set_message(const char*) {}
};
struct Request {
  std::string file;
  std::string instance_code() const { return "INS"; }
  const std::string& file_path() const { return file; }
};
struct Bridge {
  std::optional<dscc::InstanceInfo> instance;
  auto DetailInstance(const QString&) { return instance; }
};
struct Service {
  Bridge bridge_;
  bool EnsureInstanceLocal(const dscc::InstanceInfo&, const char*, Gate* gate) {
    if (!local) gate->set_code(7);
    return local;
  }
  std::vector<storage::InstanceRootBinding> InstanceRootBindings() {
    return {{"INS", mode, root.toStdString(), local, mode == Mode::kDirectory && active}};
  }
  bool Preflight(const Request* req) {
    Gate gate;
#define RootPathForInstance TestRootPathForInstance
__PREFLIGHT__
#undef RootPathForInstance
    return gate.code() == 0;
  }
};
__PLANNER__
int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  for (const auto test_mode : {Mode::kEncryptedDevice, Mode::kDirectory}) {
    for (bool sealed : {false, true}) {
      QTemporaryDir temp;
      CHECK(temp.isValid());
      root = temp.path() + "/root";
      const QString outside = temp.path() + "/outside";
      const QString incoming = temp.path() + "/incoming";
      CHECK(QDir().mkdir(root) && QDir().mkdir(outside) && QDir().mkdir(incoming));
      const QString target = outside + "/report.txt";
      QFile external(target);
      CHECK(external.open(QIODevice::WriteOnly | QIODevice::NewOnly));
      CHECK(external.write("external-preserved") == 18);
      external.close();
      const QString link = root + "/report.txt";
      CHECK(QFile::link(target, link));
      const QString input = incoming + (sealed ? "/report.txt.sealed" : "/report.txt");
      QFile source(input);
      CHECK(source.open(QIODevice::WriteOnly | QIODevice::NewOnly));
      CHECK(source.write("safe-import") == 11);
      source.close();
      mode = test_mode;
      local = active = true;
      Service service;
      dscc::InstanceInfo instance;
      instance.instance_code = "INS";
      instance.storage_mode = mode;
      service.bridge_.instance = instance;
      Request request{input.toStdString()};
      // The colliding basename escapes; it is NOT the planned destination.
      const auto bindings = service.InstanceRootBindings();
      const auto root_state = storage::ResolveInstancePath(root.toStdString(), bindings);
      CHECK(root_state.mounted == (mode == Mode::kEncryptedDevice));
      CHECK(root_state.access_active == (mode == Mode::kDirectory));
      CHECK(storage::ResolveInstancePath(link.toStdString(), bindings).instance_code.empty());
      CHECK(service.Preflight(&request));
      // Real Core planner and containment check; copy is a safe plaintext model.
      const QString destination = EnsureUniquePath(root + "/report.txt");
      CHECK(destination == root + "/report (1).txt");
      CHECK(storage::ResolveInstancePath(destination.toStdString(), bindings).instance_code == "INS");
      CHECK(QFile::copy(input, destination));
      CHECK(!QFile::copy(input, destination)); // Never overwrite the planned file either.
      QFile imported(destination);
      CHECK(imported.open(QIODevice::ReadOnly) && imported.readAll() == "safe-import");
      CHECK(QFileInfo(link).isSymLink() && QFileInfo(link).symLinkTarget() == target);
      CHECK(external.open(QIODevice::ReadOnly) && external.readAll() == "external-preserved");
      active = false;
      CHECK(!service.Preflight(&request));
      active = true; local = false;
      CHECK(!service.Preflight(&request));
      local = true;
      service.bridge_.instance.reset();
      CHECK(!service.Preflight(&request));
      mode = static_cast<Mode>(99);
      instance.storage_mode = mode;
      service.bridge_.instance = instance;
      CHECK(!service.Preflight(&request));
    }
  }
  std::cout << "import preflight regression: device/directory, plain/sealed-name models passed\n";
}
""".replace("__PREFLIGHT__", preflight).replace("__PLANNER__", planner)
with tempfile.TemporaryDirectory(prefix="dv-import-contract-") as directory:
    path = pathlib.Path(directory)
    source = path / "import_contract.cpp"
    source.write_text(harness)
    flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "Qt5Core"], text=True))
    subprocess.run(["c++", "-std=c++17", "-fPIC", f"-I{core}", str(source),
                    str(core / "dscc/core/storage/instance_paths.cpp"), *flags,
                    "-o", str(path / "import_contract")], check=True)
    subprocess.run([str(path / "import_contract")], check=True)
