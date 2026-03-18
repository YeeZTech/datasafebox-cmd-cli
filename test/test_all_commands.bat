@echo off
chcp 65001 >nul
setlocal enabledelayedexpansion

:: ============================================================
:: 数据安全柜命令行工具 (dv) 全功能测试脚本
:: ============================================================

set DV=..\build\Release\dv.exe
set TOTAL=0
set PASSED=0
set FAILED=0
set CURRENT_CMD=
set ENABLE_DELETE_TESTS=0

:: 生成4位随机数后缀
set /a RAND_SUFFIX=%RANDOM% %% 9000 + 1000
set DOMAIN1=TestDomain_%RAND_SUFFIX%_A
set DOMAIN2=TestDomain_%RAND_SUFFIX%_B
set INSTANCE1=TestInstance_%RAND_SUFFIX%
set INSTANCE_AUTH=TestInstance_%RAND_SUFFIX%_AUTH
set INSTANCE_REJ=TestInstance_%RAND_SUFFIX%_REJ
set INSTANCE_PEND=TestInstance_%RAND_SUFFIX%_PEND
set "TEST_FAILED="

echo [INFO] 本次测试使用的名称:
echo   安全域1: %DOMAIN1%
echo   安全域2: %DOMAIN2%
echo   实例: %INSTANCE1%
echo   实例(保持已授权): %INSTANCE_AUTH%
echo   实例(保持已拒绝): %INSTANCE_REJ%
echo   实例(保持待审核): %INSTANCE_PEND%
echo.

:: 检查 dv.exe 是否存在
if not exist "%DV%" (
    echo [错误] 未找到 dv.exe，请先编译项目
    echo 路径: %DV%
    goto :end
)

echo ============================================================
echo   数据安全柜命令行工具 (dv) 全功能测试
echo ============================================================
echo.

:: ============================================================
:: 1. 帮助命令测试
:: ============================================================
call :section "帮助命令测试"

call :run_cmd "%DV% --help"
call :run_cmd "%DV% --version"
call :run_cmd "%DV% auth --help"
call :run_cmd "%DV% auth login --help"
call :run_cmd "%DV% auth register --help"
call :run_cmd "%DV% domain --help"
call :run_cmd "%DV% domain create --help"
call :run_cmd "%DV% domain list --help"
call :run_cmd "%DV% instance --help"
call :run_cmd "%DV% instance create --help"
call :run_cmd "%DV% audit --help"
call :run_cmd "%DV% message --help"

:: ============================================================
:: 2. 用户认证测试 - 注册用户
:: ============================================================
call :section "用户认证测试 - 注册用户"

:: 先登出确保干净状态
%DV% auth logout >nul 2>&1

:: 注册 alice 用户 (若已存在则跳过)
call :run_cmd_allow_err "%DV% auth register -u alice -p 123456 --confirm 123456" 6

:: 注册 bob 用户 (若已存在则跳过)
call :run_cmd_allow_err "%DV% auth register -u bob -p 123456 --confirm 123456" 6

:: 注册 alice 用户
:: call :run_cmd_with_input "%DV% auth register -u alice -p" "123456" "123456"

:: 注册 bob 用户
:: call :run_cmd_with_input "%DV% auth register -u bob -p" "123456" "123456"

:: ============================================================
:: 3. 用户认证测试 - 登录登出
:: ============================================================
call :section "用户认证测试 - 登录登出"

:: alice 登录
call :run_cmd "%DV% auth login -u alice -p 123456"

:: 查看当前用户
call :run_cmd "%DV% auth whoami"

:: 登出
call :run_cmd "%DV% auth logout"

:: bob 登录
call :run_cmd "%DV% auth login -u bob -p 123456"

:: 查看当前用户
call :run_cmd "%DV% auth whoami"

:: ============================================================
:: 4. 安全域管理测试 (bob 创建安全域)
:: ============================================================
call :section "安全域管理测试 (bob 创建)"

:: create domain
call :run_cmd "%DV% domain create -n %DOMAIN1% --payer 创建者 --desc 测试安全域1"
call :run_cmd "%DV% domain create -n %DOMAIN2% --payer 使用者 --desc 测试安全域2 --users alice"

:: 查看安全域列表
call :run_cmd "%DV% domain list"
call :run_cmd "%DV% domain list --status running"
call :run_cmd "%DV% domain list --format json"

:: 查看安全域详情
call :run_cmd "%DV% domain show %DOMAIN1%"
call :run_cmd "%DV% domain show %DOMAIN1% --section info"
call :run_cmd "%DV% domain show %DOMAIN1% --section users"
call :run_cmd "%DV% domain show %DOMAIN1% --section whitelist"
call :run_cmd "%DV% domain show %DOMAIN1% --section exports"

:: update domain
call :run_cmd "%DV% domain update %DOMAIN1% --desc 更新后的描述"

:: 添加可见用户
call :run_cmd "%DV% domain add-user %DOMAIN1% -u alice"

:: ============================================================
:: 5. 安全域实例测试 - alice 申请实例
:: ============================================================
call :section "安全域实例测试 - alice 申请实例"

:: 切换到 alice
%DV% auth logout >nul 2>&1
call :run_cmd "%DV% auth login -u alice -p 123456"

:: alice 创建实例 (需要 bob 审核)
call :run_cmd "%DV% instance create -d %DOMAIN1% -n %INSTANCE1% --duration 3 --disk E:\"

:: 额外实例：用于覆盖多状态
call :run_cmd "%DV% instance create -d %DOMAIN1% -n %INSTANCE_AUTH% --duration 3 --disk E:\"
call :run_cmd "%DV% instance create -d %DOMAIN1% -n %INSTANCE_REJ% --duration 3 --disk E:\"
call :run_cmd "%DV% instance create -d %DOMAIN1% -n %INSTANCE_PEND% --duration 3 --disk E:\"

:: 查看实例列表
call :run_cmd "%DV% instance list"
call :run_cmd "%DV% instance list -d %DOMAIN1%"

:: ============================================================
:: 6. 审核测试 - bob 审核 alice 的实例申请
:: ============================================================
call :section "审核测试 - bob 审核实例申请"

:: 切换到 bob
%DV% auth logout >nul 2>&1
call :run_cmd "%DV% auth login -u bob -p 123456"

:: 查看待审核列表
call :run_cmd "%DV% audit list --domain %DOMAIN1%"
call :run_cmd "%DV% audit list --type instance --domain %DOMAIN1%"

:: 审核实例：通过/拒绝/保留待审核
call :run_cmd "%DV% audit instance %INSTANCE1% --action approve"
call :run_cmd "%DV% audit instance %INSTANCE_AUTH% --action approve"
call :run_cmd "%DV% audit instance %INSTANCE_REJ% --action reject"

:: 再次查看待审核列表（应保留 %INSTANCE_PEND% 为待审核）
call :run_cmd "%DV% audit list --type instance --domain %DOMAIN1%"

:: ============================================================
:: 7. 实例操作测试 - alice 操作实例
:: ============================================================
call :section "实例操作测试 - alice 操作实例"

:: 切换到 alice
%DV% auth logout >nul 2>&1
call :run_cmd "%DV% auth login -u alice -p 123456"

:: 查看实例详情
call :run_cmd "%DV% instance show %INSTANCE1%"

:: 验证实例多状态（待审核/已授权/已拒绝/运行中）
call :run_cmd "%DV% instance list -d %DOMAIN1% --status pending"
call :run_cmd "%DV% instance list -d %DOMAIN1% --status authorized"
call :run_cmd "%DV% instance list -d %DOMAIN1% --status rejected"

:: 启动实例 (使用 --force 跳过确认)
call :run_cmd "%DV% instance start %INSTANCE1% --force"

:: 启动后应存在运行中状态
call :run_cmd "%DV% instance list -d %DOMAIN1% --status running"

:: 添加应用白名单
call :run_cmd "%DV% instance add-whitelist %INSTANCE1% -p notepad.exe"

:: 移除应用白名单
call :run_cmd "%DV% instance remove-whitelist %INSTANCE1% -p notepad.exe"

:: 再次添加应用白名单测试
call :run_cmd "%DV% instance add-whitelist %INSTANCE1% -p excel.exe"

:: ============================================================
:: 8. 文件加密测试 - domain encrypt
:: ============================================================
call :section "文件加密测试 - domain encrypt"

:: 创建测试文件
set TEST_DIR=%~dp0test_files
set TEST_FILE=%TEST_DIR%\test_document.txt
set SEALED_FILE=%TEST_DIR%\test_document.txt.sealed

:: 清理历史测试文件，避免生成 test_document (1).txt.sealed 导致解密失败
if exist "%TEST_DIR%" (
    del /q "%TEST_DIR%\test_document*.txt" 2>nul
    del /q "%TEST_DIR%\test_document*.sealed" 2>nul
)

:: 创建测试目录和文件
if not exist "%TEST_DIR%" mkdir "%TEST_DIR%"
echo This is a test document for encryption testing. > "%TEST_FILE%"
echo Created at: %date% %time% >> "%TEST_FILE%"
echo [INFO] 创建测试文件: %TEST_FILE%

:: 使用 bob 的安全域加密文件 (切换到 bob)
%DV% auth logout >nul 2>&1
call :run_cmd "%DV% auth login -u bob -p 123456"

:: 加密文件到安全域
call :run_cmd "%DV% domain encrypt %DOMAIN1% -f %TEST_FILE%"

:: 更新 SEALED_FILE 为实际生成的文件路径
set "SEALED_FILE="
for %%f in ("%TEST_DIR%\test_document*.sealed") do set "SEALED_FILE=%%~ff"

:: 验证加密文件已生成
if defined SEALED_FILE if exist "%SEALED_FILE%" (
    echo [INFO] 加密文件已生成: %SEALED_FILE%
) else (
    echo [WARNING] 加密文件未找到，检查其他可能的路径...
)

:: ============================================================
:: 9. 文件导入测试 - instance import
:: ============================================================
call :section "文件导入测试 - instance import"

:: 切换到 alice (实例所有者)
%DV% auth logout >nul 2>&1
call :run_cmd "%DV% auth login -u alice -p 123456"

:: 创建未加密的测试文件
set PLAIN_FILE=%TEST_DIR%\plain_document.txt
echo This is a plain unencrypted document. > "%PLAIN_FILE%"
echo For import testing without encryption. >> "%PLAIN_FILE%"
echo [INFO] 创建未加密测试文件: %PLAIN_FILE%

:: 导入未加密文件
call :run_cmd "%DV% instance import %INSTANCE1% -f %PLAIN_FILE%"

:: 导入加密文件 (如果存在)
if exist "%SEALED_FILE%" (
    call :run_cmd "%DV% instance import %INSTANCE1% -f %SEALED_FILE%"
) else (
    echo [INFO] 跳过加密文件导入测试 (加密文件不存在)
)

:: ============================================================
:: 10. 文件导出申请测试 - instance export
:: ============================================================
call :section "文件导出申请测试 - instance export"

:: alice 申请导出文件
set EXPORT_FILE=E:\plain_document.txt
set "EXPORT_OUT1=%TEST_DIR%\export_approve.txt"
set "EXPORT_OUT2=%TEST_DIR%\export_reject.txt"
set "EXPORT_OUT3=%TEST_DIR%\export_pending.txt"

set "EXPORT_ID_APPROVE="
set "EXPORT_ID_REJECT="
set "EXPORT_ID_PENDING="

call :run_export "%DV%" "%INSTANCE1%" "%EXPORT_FILE%" "测试导出功能_通过" "%EXPORT_OUT1%"
if not exist "%EXPORT_OUT1%" (
    set /a FAILED+=1
    echo.
    echo [FAILED] 未生成导出输出文件: %EXPORT_OUT1%
    echo.
    echo 测试中止！
    set "TEST_FAILED=1"
    goto :show_stats
)
for /f "usebackq delims=" %%i in (`powershell -NoProfile -Command "(Select-String -Path '%EXPORT_OUT1%' -Pattern 'E\d+_\d+').Matches.Value"`) do set "EXPORT_ID_APPROVE=%%i"
if "!EXPORT_ID_APPROVE!"=="" (
    set /a FAILED+=1
    echo.
    echo [FAILED] 未能解析导出申请ID_通过
    echo.
    echo 测试中止！
    set "TEST_FAILED=1"
    goto :show_stats
)

powershell -NoProfile -Command "Start-Sleep -Seconds 2" >nul

call :run_export "%DV%" "%INSTANCE1%" "%EXPORT_FILE%" "测试导出功能_拒绝" "%EXPORT_OUT2%"
if not exist "%EXPORT_OUT2%" (
    set /a FAILED+=1
    echo.
    echo [FAILED] 未生成导出输出文件: %EXPORT_OUT2%
    echo.
    echo 测试中止！
    set "TEST_FAILED=1"
    goto :show_stats
)
for /f "usebackq delims=" %%i in (`powershell -NoProfile -Command "(Select-String -Path '%EXPORT_OUT2%' -Pattern 'E\d+_\d+').Matches.Value"`) do set "EXPORT_ID_REJECT=%%i"
if "!EXPORT_ID_REJECT!"=="" (
    set /a FAILED+=1
    echo.
    echo [FAILED] 未能解析导出申请ID_拒绝
    echo.
    echo 测试中止！
    set "TEST_FAILED=1"
    goto :show_stats
)

powershell -NoProfile -Command "Start-Sleep -Seconds 2" >nul

call :run_export "%DV%" "%INSTANCE1%" "%EXPORT_FILE%" "测试导出功能_保持待审核" "%EXPORT_OUT3%"
if not exist "%EXPORT_OUT3%" (
    set /a FAILED+=1
    echo.
    echo [FAILED] 未生成导出输出文件: %EXPORT_OUT3%
    echo.
    echo 测试中止！
    set "TEST_FAILED=1"
    goto :show_stats
)
for /f "usebackq delims=" %%i in (`powershell -NoProfile -Command "(Select-String -Path '%EXPORT_OUT3%' -Pattern 'E\d+_\d+').Matches.Value"`) do set "EXPORT_ID_PENDING=%%i"
if "!EXPORT_ID_PENDING!"=="" (
    set /a FAILED+=1
    echo.
    echo [FAILED] 未能解析导出申请ID_待审核
    echo.
    echo 测试中止！
    set "TEST_FAILED=1"
    goto :show_stats
)

echo [INFO] 导出申请ID_通过: !EXPORT_ID_APPROVE!
echo [INFO] 导出申请ID_拒绝: !EXPORT_ID_REJECT!
echo [INFO] 导出申请ID_待审核: !EXPORT_ID_PENDING!

call :run_cmd "%DV% instance show %INSTANCE1% --section exports"

:: ============================================================
:: 11. 导出审核测试 - bob 审核导出申请
:: ============================================================
call :section "导出审核测试 - bob 审核"

:: 切换到 bob (安全域创建者)
%DV% auth logout >nul 2>&1
call :run_cmd "%DV% auth login -u bob -p 123456"

:: 查看待审核的导出申请
call :run_cmd "%DV% audit list --type export --domain %DOMAIN1%"

:: 审核导出申请：通过/拒绝/保留待审核
if defined EXPORT_ID_APPROVE call :run_cmd "%DV% audit export !EXPORT_ID_APPROVE! --action approve"
if defined EXPORT_ID_REJECT call :run_cmd "%DV% audit export !EXPORT_ID_REJECT! --action reject"
if defined EXPORT_ID_PENDING echo [INFO] 保留导出申请为待审核: !EXPORT_ID_PENDING!

:: 再次查看待审核导出申请（应至少保留 1 条）
call :run_cmd "%DV% audit list --type export --domain %DOMAIN1%"

:: 验证导出申请多状态（待审核/已授权/已拒绝）
call :run_cmd "%DV% auth logout"
call :run_cmd "%DV% auth login -u alice -p 123456"
call :run_cmd "%DV% instance show %INSTANCE1% --section exports"

:: ============================================================
:: 12. 消息中心测试
:: ============================================================
call :section "消息中心测试"

:: 切换到 alice 查看消息
%DV% auth logout >nul 2>&1
call :run_cmd "%DV% auth login -u alice -p 123456"

:: 查看消息列表
call :run_cmd "%DV% message list"
call :run_cmd "%DV% message list --filter unread"
call :run_cmd "%DV% message list --page 1 --size 5"

:: 标记所有已读
call :run_cmd "%DV% message read-all"

:: ============================================================
:: ============================================================
:: 13. 安全域关闭测试
:: ============================================================
if "%ENABLE_DELETE_TESTS%"=="1" (
call :section "安全域关闭测试"

:: 切换到 bob 关闭安全域
%DV% auth logout >nul 2>&1
call :run_cmd "%DV% auth login -u bob -p 123456"

:: 关闭 DOMAIN2
call :run_cmd "%DV% domain close %DOMAIN2% --force"

:: 查看关闭后的状态
call :run_cmd "%DV% domain list --status closed"
) else (
call :section "安全域关闭测试 (已跳过)"
echo [INFO] ENABLE_DELETE_TESTS=0，跳过关闭安全域测试
)
:: ============================================================
:: 14. 删除测试
:: ============================================================
if "%ENABLE_DELETE_TESTS%"=="1" (
call :section "删除测试"

:: 切换到 alice 删除实例
%DV% auth logout >nul 2>&1
call :run_cmd "%DV% auth login -u alice -p 123456"

:: 删除实例
call :run_cmd "%DV% instance delete %INSTANCE1% --force"

:: 切换到 bob
%DV% auth logout >nul 2>&1
call :run_cmd "%DV% auth login -u bob -p 123456"

:: 移除可见用户
call :run_cmd "%DV% domain remove-user %DOMAIN1% -u alice"
) else (
call :section "删除测试 (已跳过)"
echo [INFO] ENABLE_DELETE_TESTS=0，跳过删除相关测试
)
:: 15. 最终清理和登出
:: ============================================================
call :section "最终清理"

call :run_cmd "%DV% auth logout"

:: 清理测试文件
if exist "%TEST_DIR%" (
    echo [INFO] 清理测试文件目录: %TEST_DIR%
    rmdir /s /q "%TEST_DIR%" 2>nul
)

:: ============================================================
:: 测试结果统计
:: ============================================================
echo.
echo ============================================================
echo   测试结果统计
echo ============================================================
echo   总命令数: %TOTAL%
echo   成功: %PASSED%
echo   失败: %FAILED%
echo ============================================================

if %FAILED% EQU 0 (
    echo.
    echo [SUCCESS] 所有测试通过！
) else (
    echo.
    echo [WARNING] 有 %FAILED% 个测试失败
)

goto :end

:: ============================================================
:: 辅助函数
:: ============================================================

:section
if defined TEST_FAILED exit /b
echo.
echo ────────────────────────────────────────────────────────────
echo   %~1
echo ────────────────────────────────────────────────────────────
exit /b

:run_cmd
:: 如果已经失败，跳过后续命令
if defined TEST_FAILED exit /b 1
set /a TOTAL+=1
set "CURRENT_CMD=%~1"
set "CMD_ECHO=!CURRENT_CMD!"
set "CMD_ECHO=!CMD_ECHO:^=^^!"
set "CMD_ECHO=!CMD_ECHO:<=^<!"
set "CMD_ECHO=!CMD_ECHO:>=^>!"
set "CMD_ECHO=!CMD_ECHO:|=^|!"
set "CMD_ECHO=!CMD_ECHO:&=^&!"
echo.
echo [%TOTAL%] 执行: !CMD_ECHO!
echo --------------------------------------------------------
%~1
set "ERR=!errorlevel!"
if !ERR! NEQ 0 (
    set /a FAILED+=1
    echo.
    echo [FAILED] 命令执行失败: !CMD_ECHO!
    echo [ERROR] 错误码: !ERR!
    echo.
    echo 测试中止！
    set "TEST_FAILED=1"
    goto :show_stats
)
set /a PASSED+=1
echo [OK] 成功
exit /b 0


:run_cmd_allow_err
:: 如果已经失败，跳过后续命令
if defined TEST_FAILED exit /b 1
set /a TOTAL+=1
set "CURRENT_CMD=%~1"
set "CMD_ECHO=!CURRENT_CMD!"
set "CMD_ECHO=!CMD_ECHO:^=^^!"
set "CMD_ECHO=!CMD_ECHO:<=^<!"
set "CMD_ECHO=!CMD_ECHO:>=^>!"
set "CMD_ECHO=!CMD_ECHO:|=^|!"
set "CMD_ECHO=!CMD_ECHO:&=^&!"
echo.
echo [%TOTAL%] 执行: !CMD_ECHO!
echo --------------------------------------------------------
%~1
set "ERR=!errorlevel!"
set "OK=0"
if "!ERR!"=="0" set "OK=1"
if not "%~2"=="" if "!ERR!"=="%~2" set "OK=1"
if not "%~3"=="" if "!ERR!"=="%~3" set "OK=1"
if "%OK%"=="0" (
    set /a FAILED+=1
    echo.
    echo [FAILED] 命令执行失败: !CMD_ECHO!
    echo [ERROR] 错误码: !ERR!
    echo.
    echo 测试中止！
    set "TEST_FAILED=1"
    goto :show_stats
)
set /a PASSED+=1
echo [OK] 成功
exit /b 0

:run_export
if defined TEST_FAILED exit /b 1
set /a TOTAL+=1
set "CURRENT_CMD=%~1 instance export %~2 -f %~3 --reason %~4 > %~5"
set "CMD_ECHO=!CURRENT_CMD!"
set "CMD_ECHO=!CMD_ECHO:^=^^!"
set "CMD_ECHO=!CMD_ECHO:<=^<!"
set "CMD_ECHO=!CMD_ECHO:>=^>!"
set "CMD_ECHO=!CMD_ECHO:|=^|!"
set "CMD_ECHO=!CMD_ECHO:&=^&!"
echo.
echo [%TOTAL%] 执行: !CMD_ECHO!
echo --------------------------------------------------------
"%~1" instance export %~2 -f "%~3" --reason "%~4" > "%~5"
set "ERR=!errorlevel!"
if !ERR! NEQ 0 (
    set /a FAILED+=1
    echo.
    echo [FAILED] 命令执行失败: !CMD_ECHO!
    echo [ERROR] 错误码: !ERR!
    echo.
    echo 测试中止！
    set "TEST_FAILED=1"
    goto :show_stats
)
set /a PASSED+=1
echo [OK] 成功
exit /b 0
:show_stats
echo.
echo ============================================================
echo   测试结果统计 (中止)
echo ============================================================
echo   已执行命令数: %TOTAL%
echo   成功: %PASSED%
echo   失败: %FAILED%
set "CMD_ECHO=%CURRENT_CMD%"
set "CMD_ECHO=%CMD_ECHO:^=^^%"
set "CMD_ECHO=%CMD_ECHO:<=^<%"
set "CMD_ECHO=%CMD_ECHO:>=^>%"
set "CMD_ECHO=%CMD_ECHO:|=^|%"
set "CMD_ECHO=%CMD_ECHO:&=^&%"
echo   失败命令: %CMD_ECHO%
echo ============================================================
goto :end

:get_and_audit_instance
if defined TEST_FAILED exit /b
:: 获取实例ID并审核
set "INSTANCE_ID="
for /f "tokens=3" %%i in ('%DV% instance list -d %DOMAIN1% 2^>nul ^| findstr /r "inst_"') do (
    set "INSTANCE_ID=%%i"
)
if defined INSTANCE_ID (
    set "INSTANCE_ID=!INSTANCE_ID:...=!"
    echo [INFO] 找到实例ID: !INSTANCE_ID!
    call :run_cmd "%DV% audit instance-detail !INSTANCE_ID!"
    call :run_cmd "%DV% audit instance !INSTANCE_ID! --action approve"
) else (
    echo [WARNING] 未找到待审核的实例ID，跳过审核测试
)
exit /b

:end
echo.
echo 按任意键退出...
pause >nul
exit /b
