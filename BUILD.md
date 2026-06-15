# 数据安全柜命令行工具（dv）Linux 编译说明

本文档以当前 `CMakeLists.txt` 为准，描述当前仓库可用的构建方式。

## 1. 架构说明

自 v2.0.0 起，本项目只承担 **UI（TUI）层与 Bridge 层**：

- 安全域/审核/消息等核心业务逻辑统一由 **DSCC-SDK**（`data-safebox-core`，动态库 `libdscc_core` / `libdscc_common`）处理；
- 本项目的 `src/bridge/` 将 SDK 的 Qt 异步信号模型适配为命令行同步调用；
- 登录回调、用户搜索、欠费检查等认证侧接口由 `src/bridge/backend_client.cpp` 直连后端（与桌面客户端 CasdoorHelper 职责对应）。

旧版的本地数据库（WCDB）、HTTP（libcurl）、密钥（YCrypto/secp256k1）、磁盘（libcryptsetup）与内核模块交互等代码已移除。

## 2. 系统要求与依赖

- Linux（`CMakeLists.txt` 在非 Linux 平台直接报错）
- CMake 3.14+，C++17 编译器（GCC 7+ / Clang 5+）
- Qt 5.12+（Core、Network）
- 已编译的 DSCC-SDK（`data-safebox-core` 检出目录，先在其中完成构建）

Ubuntu / Debian：

```bash
sudo apt-get update
sudo apt-get install -y cmake build-essential qtbase5-dev
```

## 3. CMake 配置输入

### 3.1 必填变量

| 变量名 | 说明 |
| --- | --- |
| `DSCC_DIR` | DSCC-SDK 路径：`data-safebox-core` 检出目录（含 `dscc/` 头文件与 `build_debug/lib` 等构建产物），或打包目录（`include/` + `lib/` 布局）。也可用环境变量 `DSCC_DIR` 提供 |
| `OPENBAO_SERVICE_URL` | OpenBao 服务地址；配置阶段必须显式传入 |

### 3.2 常用编译期变量

| 变量名 | 说明 |
| --- | --- |
| `DOMAIN_MGR_SERVICE_URL` | 后端 API 基地址 |
| `DIANSHU_SSO_SERVICE_URL` | Casdoor SSO 基地址 |
| `CASDOOR_CLIENT_ID` | Casdoor 客户端 ID（默认取环境变量） |
| `CASDOOR_REDIRECT_URI` | CLI 登录的 OAuth 回调地址 |
| `CASDOOR_STATE_URL` | CLI 登录的 OAuth state 地址 |

## 4. 构建步骤

先构建 DSCC-SDK：

```bash
cd /path/to/data-safebox-core
cmake -S . -B build_debug && cmake --build build_debug -j$(nproc) --target dscc_core
```

再构建本项目：

```bash
cd /path/to/datasafebox-cmd-cli
mkdir -p build && cd build
cmake .. \
  -DDSCC_DIR=/path/to/data-safebox-core \
  -DOPENBAO_SERVICE_URL=https://kms.example.com:8100 \
  -DDOMAIN_MGR_SERVICE_URL=https://dsbox.example.com \
  -DDIANSHU_SSO_SERVICE_URL=https://sso.example.com \
  -DCASDOOR_REDIRECT_URI=https://account.example.com/callback/ \
  -DCASDOOR_STATE_URL=https://example.com/cliCallback
make -j$(nproc)
```

可执行文件输出到 `bin/dv`，运行期通过 RPATH 定位 `DSCC_DIR` 下的 `libdscc_core.so`。

## 5. 测试

```bash
cd build && ctest --output-on-failure
```

- `utils_contract`：字符串/校验工具契约
- `cli_contract_smoke`：命令解析、帮助/版本、未登录拦截、instance 占位等 CLI 契约

## 6. 本地数据目录

运行期数据位于 `$DV_DATA_DIR`（未设置时为 `~/.local/share/dv`）：

```
meta.db                        DSCC AppAssets 元数据库
session.json                   CLI 登录会话（0600）
users/<sha256(uid)>/domain.db  各用户的 DSCC 域数据库
logs/dscc-core.log             DSCC 核心日志
```

## 7. 已知遗留

- `dv instance` 功能尚未迁移至 DSCC-SDK，当前为占位提示。
- `tools/build_deb.sh`（deb 打包 + trammel 内核模块）属于实例功能配套，未随本次重构更新；打包运行时依赖需改为 Qt5 + DSCC 动态库后再启用。
