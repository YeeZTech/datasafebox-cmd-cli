#include <iostream>
#include <string>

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
    CHECK_OR_FAIL(utils::Trim("  abc \t\n") == "abc", "Trim should strip whitespace");
    CHECK_OR_FAIL(utils::Trim("   ") == "", "Trim of blanks should be empty");
  }

  {
    const auto tokens = utils::Split("a, b ,,c", ',');
    CHECK_OR_FAIL(tokens.size() == 3 && tokens[0] == "a" && tokens[1] == "b" && tokens[2] == "c",
                  "Split should trim tokens and drop empties");
    CHECK_OR_FAIL(utils::Join({"a", "b", "c"}, "-") == "a-b-c", "Join basic");
    CHECK_OR_FAIL(utils::ToLower("AbC") == "abc", "ToLower basic");
  }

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
                  "TryParseLongLong large parse");
    CHECK_OR_FAIL(!utils::TryParseLongLong("12x", &value),
                  "TryParseLongLong should reject trailing junk");
  }

  {
    int page = 0;
    std::string error;
    CHECK_OR_FAIL(utils::ParsePositiveIntOption("", "--page", 1, &page, &error) && page == 1,
                  "ParsePositiveIntOption empty uses default");
    CHECK_OR_FAIL(utils::ParsePositiveIntOption("3", "--page", 1, &page, &error) && page == 3,
                  "ParsePositiveIntOption parses value");
    CHECK_OR_FAIL(!utils::ParsePositiveIntOption("0", "--page", 1, &page, &error) && !error.empty(),
                  "ParsePositiveIntOption should reject non-positive value");
  }

  {
    CHECK_OR_FAIL(utils::Utf8CodePointCount("abc") == 3, "Utf8CodePointCount ascii");
    CHECK_OR_FAIL(utils::Utf8CodePointCount("数据域") == 3, "Utf8CodePointCount chinese");
    std::string error;
    CHECK_OR_FAIL(utils::ValidateMaxUtf8Length("12345", 5, "too long", &error),
                  "ValidateMaxUtf8Length at limit should pass");
    CHECK_OR_FAIL(
        !utils::ValidateMaxUtf8Length("123456", 5, "too long", &error) && error == "too long",
        "ValidateMaxUtf8Length over limit should fail");
  }

  // 这一组用例与 CoreLib 的 test/core/ops/gtest_validation.cpp 是**同一份规则的
  // 两个副本**：瘦客户端不链接 CoreLib，只能自带一份前置校验（见 utils.h 的注释）。
  // 改规则时两边一起改，这里的边界值负责让"只改了一边"当场失败。
  {
    std::string error;
    CHECK_OR_FAIL(utils::ValidateDomainName("研发数据域", &error), "domain name chinese ok");
    CHECK_OR_FAIL(utils::ValidateDomainName("dev_data-01", &error), "domain name ascii ok");
    CHECK_OR_FAIL(!utils::ValidateDomainName("a", &error), "domain name too short");
    CHECK_OR_FAIL(!utils::ValidateDomainName("bad name", &error),
                  "domain name with space should fail");

    // 长度边界按码点计：2 与 32 合法，1 与 33 不合法；汉字同样一个算一个。
    CHECK_OR_FAIL(utils::ValidateDomainName("ab", &error), "domain name min length ok");
    CHECK_OR_FAIL(utils::ValidateDomainName(std::string(32, 'a'), &error),
                  "domain name max length ok");
    CHECK_OR_FAIL(!utils::ValidateDomainName(std::string(33, 'a'), &error),
                  "domain name over max length");
    std::string cjk32;
    for (int i = 0; i < 32; ++i) {
      cjk32 += "中";
    }
    CHECK_OR_FAIL(utils::ValidateDomainName(cjk32, &error),
                  "32 cjk chars ok (counted by code point)");
    CHECK_OR_FAIL(!utils::ValidateDomainName(cjk32 + "中", &error), "33 cjk chars rejected");

    // 字符集：仅中英文、数字、下划线、连字符。
    for (const char* bad : {"a.b", "a/b", "a@b", "a b"}) {
      CHECK_OR_FAIL(!utils::ValidateDomainName(bad, &error),
                    "domain name charset rejects punctuation");
    }

    // 描述/原因上限 500，同样按码点计。
    CHECK_OR_FAIL(utils::ValidateMaxUtf8Length(std::string(500, 'x'), 500, "too long", &error),
                  "description at limit ok");
    CHECK_OR_FAIL(!utils::ValidateMaxUtf8Length(std::string(501, 'x'), 500, "too long", &error),
                  "description over limit rejected");
  }

  std::cout << "utils_contract passed" << std::endl;
  return 0;
}
