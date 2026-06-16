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

### 3.2 双环境编译期变量

单个 `dv` 二进制内置 **test/prod 两套**端点配置，运行时由用户选择（见 §7 的
`dv config`）。每套端点用 `PROD_<KEY>` / `TEST_<KEY>` 注入。未显式提供 `PROD_*`/
`TEST_*` 时，回退到同名旧变量（两环境取同值），保证旧的单环境构建命令仍可编译。

| 变量名（`<ENV>` ∈ `PROD` / `TEST`） | 说明 |
| --- | --- |
| `<ENV>_DOMAIN_MGR_SERVICE_URL` | 后端 API 基地址（同时作 DSCC domain manager / server_url） |
| `<ENV>_DIANSHU_SSO_SERVICE_URL` | Casdoor SSO 基地址（同时作 DSCC 用户查询服务） |
| `<ENV>_OPENBAO_SERVICE_URL` | OpenBao KMS 地址 |
| `<ENV>_CASDOOR_CLIENT_ID` | Casdoor 客户端 ID |
| `<ENV>_CASDOOR_REDIRECT_URI` | CLI 登录的 OAuth 回调地址 |
| `<ENV>_CASDOOR_STATE_URL` | CLI 登录的 OAuth state 地址 |

> 说明：所有端点均无默认值，缺省即注入空串。空端点仍可编译（便于纯编译验证），
> 但运行期相关命令会因端点为空而失败。正式包由 `tools/build_deb.sh` 从
> `tools/build_env/{prod,test}.env` 注入两套真值。

## 4. 构建步骤

先构建 DSCC-SDK：

```bash
cd /path/to/data-safebox-core
cmake -S . -B build_debug && cmake --build build_debug -j$(nproc) --target dscc_core
```

再构建本项目（开发期可只给 `DSCC_DIR`，端点留空即可编译；需要联调时按环境注入）：

```bash
cd /path/to/datasafebox-cmd-cli
cmake -S . -B build \
  -DDSCC_DIR=/path/to/data-safebox-core \
  -DPROD_DOMAIN_MGR_SERVICE_URL=https://dsbox.example.com \
  -DPROD_DIANSHU_SSO_SERVICE_URL=https://sso.example.com \
  -DPROD_OPENBAO_SERVICE_URL=https://kms.example.com:8200 \
  -DPROD_CASDOOR_REDIRECT_URI=https://account.example.com/callback/ \
  -DPROD_CASDOOR_STATE_URL=https://example.com/cliCallback \
  -DTEST_DOMAIN_MGR_SERVICE_URL=https://test-dsbox.example.com \
  -DTEST_DIANSHU_SSO_SERVICE_URL=https://test-sso.example.com \
  -DTEST_OPENBAO_SERVICE_URL=https://kms.example.com:8100 \
  -DTEST_CASDOOR_REDIRECT_URI=https://test-account.example.com/callback/ \
  -DTEST_CASDOOR_STATE_URL=https://test.example.com/cliCallback
cmake --build build -j$(nproc)
```

可执行文件输出到 `bin/dv`，运行期通过 RPATH 定位 `DSCC_DIR` 下的 `libdscc_core.so`。

## 5. 测试

```bash
cd build && ctest --output-on-failure
```

- `utils_contract`：字符串/校验工具契约
- `cli_contract_smoke`：命令解析、帮助/版本、未登录拦截、instance 占位等 CLI 契约

## 6. 环境选择与本地数据目录

单个 `dv` 内置 test/prod 两套配置，运行时按以下优先级选择当前环境：

```
--env <test|prod>  >  DV_ENV 环境变量  >  config use 持久化默认  >  内置默认(prod)
```

```bash
dv config show          # 查看当前环境与端点
dv config use test      # 设置持久化默认环境
dv --env prod domain list   # 仅本次命令使用 prod
```

运行期数据位于 `$DV_DATA_DIR`（未设置时为 `~/.local/share/dv`），**按环境隔离**：

```
config.ini                          共享:持久化的默认环境
<env>/meta.db                       DSCC AppAssets 元数据库
<env>/session.json                  CLI 登录会话（0600）
<env>/users/<sha256(uid)>/domain.db 各用户的 DSCC 域数据库
<env>/logs/dscc-core.log            DSCC 核心日志
```

其中 `<env>` 为 `test` / `prod`。两环境数据互不干扰，可同时保持登录、随时互切。
旧的扁平布局（无环境段）在首次运行时会自动迁移到当前环境目录下。

## 7. 已知遗留

- `dv instance` 功能尚未迁移至 DSCC-SDK，当前为占位提示。
- `tools/build_deb.sh` 已更新为**单包双环境**（同时从 `tools/build_env/{prod,test}.env`
  注入两套配置，产物不再带环境后缀；`--env` 参数保留但忽略）。但该脚本的 trammel
  内核模块打包部分依赖 `trammel_lkm/` 源码目录，当前仓库缺失该目录，完整打包仍会在
  该步骤中止——属与本次环境改造无关的既有遗留。
