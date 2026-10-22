// Core-model boundary contracts. Only temporary files and read-only probes.
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <iostream>

#include "daemon/proto_convert.h"

#define CHECK(condition)                                                \
  do {                                                                  \
    if (!(condition)) {                                                 \
      std::cerr << "failed at " << __LINE__ << ": " #condition << '\n'; \
      return 1;                                                         \
    }                                                                   \
  } while (false)

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  namespace wire = dvagent::v1;
  namespace storage = dscc::storage;
  using Mode = dscc::InstanceStorageMode;
  using namespace daemon_convert;
  static_assert(static_cast<uint32_t>(Mode::kEncryptedDevice) == 0);
  static_assert(static_cast<uint32_t>(Mode::kDirectory) == 1);
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const QString root = temp.path() + "/root";
  CHECK(QDir().mkdir(root));
  QFile marker(root + "/marker");
  CHECK(marker.open(QIODevice::WriteOnly));
  CHECK(marker.write("preserve") == 8);
  marker.close();

  wire::InstanceInfo request;
  CHECK(request.storage_mode() == wire::INSTANCE_STORAGE_MODE_ENCRYPTED_DEVICE);
  CHECK(!IsValidInstanceCreateStorage(request));
  request.set_disk_partition("/dev/mock");
  CHECK(IsValidInstanceCreateStorage(request));
  auto legacy = ToInstanceInfo(request);
  CHECK(legacy.storage_mode == Mode::kEncryptedDevice && legacy.directory_path.isEmpty());
  request.set_directory_path(root.toStdString());
  CHECK(!IsValidInstanceCreateStorage(request));
  request.set_storage_mode(wire::INSTANCE_STORAGE_MODE_DIRECTORY);
  CHECK(!IsValidInstanceCreateStorage(request));
  request.clear_disk_partition();
  CHECK(IsValidInstanceCreateStorage(request));
  request.set_volumn_id("block-uuid");
  CHECK(!IsValidInstanceCreateStorage(request));
  request.clear_volumn_id();
  for (const std::string& path : {std::string(), std::string("relative"), std::string("/"),
                                  std::string("/tmp/with\0nul", 13)}) {
    request.set_directory_path(path);
    CHECK(!IsValidInstanceCreateStorage(request));
  }
  request.set_directory_path(root.toStdString());
  request.set_instance_code("INS");
  request.set_domain_code("DOM");
  request.set_instance_name("directory");
  request.set_creator_user_id("user");
  request.set_access_active(true);
  request.set_directory_available(true);
  auto directory = ToInstanceInfo(request);
  CHECK(directory.storage_mode == Mode::kDirectory && directory.directory_path == root);
  CHECK(directory.disk_partition.isEmpty() && directory.volumn_id.isEmpty());
  CHECK(!directory.access_active && !directory.directory_available);
  CHECK(storage::RootPathForInstance(directory) == root.toStdString());
  CHECK(ProbeInstanceLocality(directory, true) == kLocalityDeviceMissing);
  CHECK(CanReleaseUnavailableDirectory(directory));
  CHECK(OwnedMountPointForCleanup(directory).empty());
  directory.directory_available = true;
  directory.access_active = true;
  directory.creator_user_id = "user";
  CHECK(ProbeInstanceLocality(directory, false) == kLocalityAvailable);
  FillContext ctx;
  ctx.current_user_id = "user";
  wire::InstanceInfo output;
  Fill(&output, directory, ctx);
  CHECK(output.storage_mode() == wire::INSTANCE_STORAGE_MODE_DIRECTORY);
  CHECK(output.directory_path() == root.toStdString());
  CHECK(output.mount_point() == root.toStdString() && !output.mounted());
  CHECK(output.access_active() && output.directory_available());
  CHECK(output.locality() == kLocalityAvailable && output.can_manage());
  directory.directory_available = false;
  Fill(&output, directory, ctx);
  CHECK(output.locality() == kLocalityDeviceMissing && !output.mounted());
  CHECK(!storage::RootBindingForInstance(directory).access_active);
  directory.directory_path.clear();
  CHECK(ProbeInstanceLocality(directory, true) == kLocalityNotOnThisMachine);
  CHECK(!CanReleaseUnavailableDirectory(directory));
  CHECK(OwnedMountPointForCleanup(directory).empty());
  directory.directory_path = root;
  directory.disk_partition = "/dev/mock";
  CHECK(!CanReleaseUnavailableDirectory(directory));
  directory.disk_partition.clear();
  directory.volumn_id = "block-uuid";
  CHECK(!CanReleaseUnavailableDirectory(directory));
  directory.volumn_id.clear();
  directory.storage_mode = static_cast<Mode>(99);
  CHECK(ProbeInstanceLocality(directory, true) == kLocalityDeviceMissing);
  CHECK(!CanReleaseUnavailableDirectory(directory));
  CHECK(OwnedMountPointForCleanup(directory).empty());
  CHECK(storage::RootPathForInstance(directory).empty());
  request.set_storage_mode(static_cast<wire::InstanceStorageMode>(99));
  CHECK(!IsValidInstanceCreateStorage(request));
  CHECK(static_cast<uint32_t>(ToInstanceInfo(request).storage_mode) == 99);

  legacy.instance_code = "INS_device";
  CHECK(storage::RootPathForInstance(legacy) == "/mnt/INS_device");
  CHECK(OwnedMountPointForCleanup(legacy) == "/mnt/INS_device");
  legacy.directory_path = root;
  CHECK(OwnedMountPointForCleanup(legacy).empty());
  directory.storage_mode = Mode::kDirectory;
  directory.directory_path = "/mnt/INS";
  CHECK(OwnedMountPointForCleanup(directory).empty());  // Shape never authorizes rmdir.

  // The actual core root resolver, with a disposable tree and no real mounts.
  const std::string base = root.toStdString();
  CHECK(QDir().mkdir(root + "/nested"));
  const QString outside = temp.path() + "/outside";
  CHECK(QDir().mkdir(outside));
  CHECK(QFile::link(outside, root + "/escape"));
  directory.directory_path = root;
  directory.directory_available = true;
  directory.access_active = true;
  auto binding = storage::RootBindingForInstance(directory);
  CHECK(binding.available && binding.access_active && binding.root_path == base);
  std::vector<storage::InstanceRootBinding> bindings{binding};
  auto resolved = storage::ResolveInstancePath(base, bindings);
  CHECK(resolved.instance_code == "INS" && resolved.is_mount_root);
  CHECK(!resolved.mounted && resolved.access_active && resolved.storage_mode == Mode::kDirectory);
  CHECK(storage::ResolveInstancePath(base + "/marker", bindings).instance_code == "INS");
  CHECK(storage::ResolveInstancePath(base + "-other/file", bindings).instance_code.empty());
  CHECK(storage::ResolveInstancePath(base + "/escape/new-file", bindings).instance_code.empty());
  CHECK(storage::InstanceRootsOverlap(base, base + "/nested"));
  CHECK(storage::InstanceRootsOverlap(base + "/nested", base));
  CHECK(storage::InstanceRootsOverlap(base, base));
  CHECK(!storage::InstanceRootsOverlap(base, base + "-other"));
  auto nested = binding;
  nested.instance_code = "nested";
  nested.root_path = base + "/nested";
  nested.available = false;
  nested.access_active = true;
  bindings.push_back(nested);
  resolved = storage::ResolveInstancePath(base + "/nested/missing/tail", bindings);
  CHECK(resolved.instance_code == "nested" && !resolved.access_active && !resolved.mounted);
  bindings.push_back(nested);
  CHECK(storage::ResolveInstancePath(base + "/nested/file", bindings).instance_code.empty());
  CHECK(marker.open(QIODevice::ReadOnly));
  CHECK(marker.readAll() == "preserve");
  marker.close();
  CHECK(QFileInfo(root).isDir());
  std::cout << "directory_mode_daemon_contract passed (temporary paths only)\n";
  return 0;
}
