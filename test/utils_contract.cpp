#include <iostream>
#include <string>
#include <vector>

#include "utils/json_helper.h"
#include "utils/utils.h"

namespace {

#define CHECK_OR_FAIL(condition, message) \
  do {                                    \
    if (!(condition)) {                   \
      std::cerr << message << std::endl;  \
      return 1;                           \
    }                                     \
  } while (0)

}  // namespace

int main() {
  {
    int value = 0;
    CHECK_OR_FAIL(utils::TryParseInt("42", &value) && value == 42, "TryParseInt basic parse");
    CHECK_OR_FAIL(utils::TryParseInt(" 7 ", &value) && value == 7, "TryParseInt trim parse");
    CHECK_OR_FAIL(!utils::TryParseInt("abc", &value), "TryParseInt should reject alpha input");
    CHECK_OR_FAIL(!utils::TryParseInt("999999999999", &value),
                  "TryParseInt should reject overflow");
  }

  {
    long long value = 0;
    CHECK_OR_FAIL(utils::TryParseLongLong("922337203685477580", &value) && value > 0,
                  "TryParseLongLong basic parse");
    CHECK_OR_FAIL(!utils::TryParseLongLong("12x", &value),
                  "TryParseLongLong should reject trailing text");
  }

  {
    unsigned char byte = 0;
    CHECK_OR_FAIL(utils::TryParseHexByte("ff", &byte) && byte == 0xFF,
                  "TryParseHexByte should parse lowercase hex");
    CHECK_OR_FAIL(utils::TryParseHexByte("0A", &byte) && byte == 0x0A,
                  "TryParseHexByte should parse uppercase hex");
    CHECK_OR_FAIL(!utils::TryParseHexByte("gg", &byte),
                  "TryParseHexByte should reject invalid hex");
  }

  {
    int page = 0;
    std::string error;
    CHECK_OR_FAIL(utils::ParsePositiveIntOption("", "--page", 1, &page, &error) && page == 1,
                  "ParsePositiveIntOption should apply default");
    CHECK_OR_FAIL(utils::ParsePositiveIntOption("3", "--page", 1, &page, &error) && page == 3,
                  "ParsePositiveIntOption should parse positive numbers");
    CHECK_OR_FAIL(!utils::ParsePositiveIntOption("0", "--page", 1, &page, &error) &&
                      error.find("正整数") != std::string::npos,
                  "ParsePositiveIntOption should reject non-positive numbers");
  }

  {
    const std::string json =
        "{\"name\":\"line1\\nline2\",\"data\":{\"value\":1},"
        "\"items\":[{\"id\":\"one\"}],\"status\":null}";
    auto obj = json_helper::ParseJsonObject(json);
    CHECK_OR_FAIL(obj["name"] == "line1\nline2", "ParseJsonObject should unescape strings");
    CHECK_OR_FAIL(obj["data"] == "{\"value\":1}", "ParseJsonObject should keep nested objects");
    CHECK_OR_FAIL(obj["items"] == "[{\"id\":\"one\"}]",
                  "ParseJsonObject should keep nested arrays");
    CHECK_OR_FAIL(obj["status"] == "null", "ParseJsonObject should preserve null literal");
  }

  {
    std::vector<std::string> paths = {"/bin/ls", "/usr/bin/env"};
    const std::string json = json_helper::VectorToJsonArray(paths);
    const std::vector<std::string> parsed = json_helper::JsonArrayToVector(json);
    CHECK_OR_FAIL(parsed == paths, "JSON string array roundtrip failed");
    const std::vector<std::string> whitelist =
        json_helper::ParseWhitelistFromExtra("{\"whitelist\":[\"/tmp/a\",\"/tmp/b\"]}");
    CHECK_OR_FAIL(whitelist.size() == 2 && whitelist[1] == "/tmp/b",
                  "ParseWhitelistFromExtra failed");
  }

  {
    const std::string files_json =
        "[{\"fileCode\":\"code-1\",\"fileName\":\"report.txt\",\"filePath\":\"/tmp/report.txt\","
        "\"fileHash\":\"hash-1\",\"fileSize\":\"12\",\"approveSig\":\"sig\"},"
        "{\"file_code\":\"code-2\",\"file_name\":\"broken.txt\",\"file_path\":\"/tmp/broken.txt\","
        "\"file_size\":\"oops\"}]";
    const std::vector<FileItem> items = json_helper::JsonArrayToFileItems(files_json);
    CHECK_OR_FAIL(items.size() == 2, "JsonArrayToFileItems should keep both entries");
    CHECK_OR_FAIL(items[0].file_code == "code-1" && items[0].file_size == 12,
                  "JsonArrayToFileItems should parse alias fields and size");
    CHECK_OR_FAIL(items[1].file_code == "code-2" && items[1].file_size == 0,
                  "JsonArrayToFileItems should default invalid sizes to 0");
  }

  {
    std::string device_path;
    CHECK_OR_FAIL(utils::BuildDevicePathFromMountSource("/dev/nvme0n1p1", device_path) &&
                      device_path == "/dev/nvme0n1p1",
                  "BuildDevicePathFromMountSource should keep /dev path");
    CHECK_OR_FAIL(utils::BuildDevicePathFromMountSource("UUID=abc-123", device_path) &&
                      device_path == "/dev/disk/by-uuid/abc-123",
                  "BuildDevicePathFromMountSource should expand UUID source");
    CHECK_OR_FAIL(!utils::BuildDevicePathFromMountSource("tmpfs", device_path),
                  "BuildDevicePathFromMountSource should reject non-device source");
  }

  {
    CHECK_OR_FAIL(utils::ExactInputMatches("/dev/sdb1", "/dev/sdb1"),
                  "ExactInputMatches should accept identical strings");
    CHECK_OR_FAIL(!utils::ExactInputMatches("/dev/sdb1", "/dev/sdb2"),
                  "ExactInputMatches should reject different strings");
    CHECK_OR_FAIL(!utils::ExactInputMatches(" /dev/sdb1", "/dev/sdb1"),
                  "ExactInputMatches should not trim leading spaces");
    CHECK_OR_FAIL(!utils::ExactInputMatches("/dev/sdb1 ", "/dev/sdb1"),
                  "ExactInputMatches should not trim trailing spaces");
    CHECK_OR_FAIL(!utils::ExactInputMatches("/DEV/SDB1", "/dev/sdb1"),
                  "ExactInputMatches should remain case-sensitive");
  }

  return 0;
}
