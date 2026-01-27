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
set "TEST_FAILED="

echo [INFO] 本次测试使用的名称:
echo   安全域1: %DOMAIN1%
echo   安全域2: %DOMAIN2%
echo   实例: %INSTANCE1%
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
call :run_cmd "%DV% audit list"
call :run_cmd "%DV% audit list --type instance"

:: 审核实例 (使用实例名称)
call :run_cmd "%DV% audit instance %INSTANCE1% --action approve"

:: ============================================================
:: 7. 实例操作测试 - alice 操作实例
:: ============================================================
call :section "实例操作测试 - alice 操作实例"

:: 切换到 alice
%DV% auth logout >nul 2>&1
call :run_cmd "%DV% auth login -u alice -p 123456"

:: 查看实例详情
call :run_cmd "%DV% instance show %INSTANCE1%"

:: 启动实例 (使用 --force 跳过确认)
call :run_cmd "%DV% instance start %INSTANCE1% --force"

:: 添加白名单
call :run_cmd "%DV% instance add-whitelist %INSTANCE1% -p notepad.exe"

:: 移除白名单
call :run_cmd "%DV% instance remove-whitelist %INSTANCE1% -p notepad.exe"

:: 再次添加白名单测试
call :run_cmd "%DV% instance add-whitelist %INSTANCE1% -p excel.exe"

:: ============================================================
:: 8. 文件加密测试 - domain encrypt
:: ============================================================
call :section "文件加密测试 - domain encrypt"

:: 创建测试文件
set TEST_DIR=%~dp0test_files
set TEST_FILE=%TEST_DIR%\test_document.txt
set SEALED_FILE=%TEST_DIR%\test_document.txt.sealed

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

:: 验证加密文件已生成
if exist "%SEALED_FILE%" (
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
call :run_cmd "%DV% instance export %INSTANCE1% -f %EXPORT_FILE% --reason 测试导出功能"

:: ============================================================
:: 11. 导出审核测试 - bob 审核导出申请
:: ============================================================
call :section "导出审核测试 - bob 审核"

:: 切换到 bob (安全域创建者)
%DV% auth logout >nul 2>&1
call :run_cmd "%DV% auth login -u bob -p 123456"

:: 查看待审核的导出申请
call :run_cmd "%DV% audit list --type export"

:: 审核导出申请 - 使用 tokens 和 delims 直接提取第2列(申请编号)
set "EXPORT_ID="
for /f "tokens=1,2,3,4 delims=|" %%a in ('%DV% audit list --type export 2^>nul') do (
    set "COL2=%%b"
    if defined COL2 (
        for /f "tokens=1" %%x in ("!COL2!") do (
            set "TRIMMED=%%x"
            if "!TRIMMED:~0,1!"=="E" (
                if not defined EXPORT_ID set "EXPORT_ID=!TRIMMED!"
            )
        )
    )
)
if defined EXPORT_ID (
    echo [INFO] 找到导出申请ID: !EXPORT_ID!
    call :run_cmd "%DV% audit export !EXPORT_ID! --action approve"
) else (
    echo [INFO] 未找到待审核的导出申请，跳过导出审核
)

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
echo.
echo [%TOTAL%] 执行: %CURRENT_CMD%
echo --------------------------------------------------------
%~1
if !errorlevel! NEQ 0 (
    set /a FAILED+=1
    echo.
    echo [FAILED] 命令执行失败: %CURRENT_CMD%
    echo [ERROR] 错误码: !errorlevel!
    echo.
    echo 测试中止！
    set "TEST_FAILED=1"
    exit /b 1
)
set /a PASSED+=1
echo [OK] 成功
exit /b 0


:run_cmd_allow_err
:: 如果已经失败，跳过后续命令
if defined TEST_FAILED exit /b 1
set /a TOTAL+=1
set "CURRENT_CMD=%~1"
echo.
echo [%TOTAL%] 执行: %CURRENT_CMD%
echo --------------------------------------------------------
%~1
set "ERR=%errorlevel%"
set "OK=0"
if "%ERR%"=="0" set "OK=1"
if not "%~2"=="" if "%ERR%"=="%~2" set "OK=1"
if not "%~3"=="" if "%ERR%"=="%~3" set "OK=1"
if "%OK%"=="0" (
    set /a FAILED+=1
    echo.
    echo [FAILED] 命令执行失败: %CURRENT_CMD%
    echo [ERROR] 错误码: %ERR%
    echo.
    echo 测试中止！
    set "TEST_FAILED=1"
    exit /b 1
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
echo   失败命令: %CURRENT_CMD%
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
