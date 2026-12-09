# C++ Style Guide

本项目 C++ 代码以 Google C++ Style Guide 为基准，并通过 `.clang-format`、`.clang-tidy`
和 `tools/` 下的脚本落地。

## Scope

- `tools/format_cpp.sh` 会格式化 `src/` 和 `test/` 下的 `*.cpp`、`*.h`、`*.hpp`
- `tools/lint_cpp.sh` 会对 `src/` 下的 `*.cpp` 逐个运行 `clang-tidy`
- 头文件诊断是否出现，还受 `.clang-tidy` 中 `HeaderFilterRegex` 限制；当前只覆盖 `src/cli` 的命令头文件，以及 `src/crypto`、`src/db`、`src/kernel`、`src/net`、`src/storage`、`src/utils` 下的头文件
- `tools/` 等其他目录不在当前格式化和 lint 脚本的默认覆盖范围内

## Naming

- namespace: `lower_case`
- class / struct / enum / type alias: `CamelCase`
- function / method: `CamelCase`
- variable / parameter: `lower_case`
- private / protected member: `lower_case_`
- constant: `kCamelCase`
- macro: `ALL_CAPS`
- file name: `lower_case_with_underscores`
- header guard: `DATASAFEBOX_CMD_CLI_<PATH>_H_`

## External Interfaces

下面这些外部接口名不因为代码风格重构而改变：

- 后端 API 的 JSON key
- SQLite 列名和表名
- CLI 参数名和命令名
- 与内核 ioctl 协议对齐的结构体、宏和字段名

如果内部 C++ 字段名发生重构，序列化和反序列化仍需保持现有外部协议不变。

与 `trammel_lkm/include/uapi/{trammel_dev,trammel_genl}.h` 对齐的 UAPI 头文件（现由 CoreLib 与 `trammel_lkm` 维护）只做格式化、include guard 和
include 顺序整理，不做协议级命名修改。

## Local Commands

格式化：

```bash
tools/format_cpp.sh
cmake --build build --target format_cpp
```

静态检查：

```bash
tools/lint_cpp.sh
cmake --build build --target lint_cpp
```

运行 `tools/lint_cpp.sh` 前，需要先生成 `compile_commands.json`，例如：

```bash
cmake -S . -B build -DOPENBAO_SERVICE_URL=http://127.0.0.1:8200
```

脚本默认从 `build/compile_commands.json` 读取编译参数；如需改用其他构建目录，可先设置
`BUILD_DIR=/path/to/build`。
