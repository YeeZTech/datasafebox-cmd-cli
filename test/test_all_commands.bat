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

:: 注册 alice 用户
:: call :run_cmd_with_input "%DV% auth register -u alice -p" "123456" "123456"

:: 注册 bob 用户
:: call :run_cmd_with_input "%DV% auth register -u bob -p" "123456" "123456"

:: ============================================================
:: 3. 用户认证测试 - 登录登出
:: ============================================================
call :section "用户认证测试 - 登录登出"

:: alice 登录
call :run_cmd_with_input "%DV% auth login -u alice -p 123456"

:: 查看当前用户
call :run_cmd "%DV% auth whoami"

:: 登出
call :run_cmd "%DV% auth logout"

:: bob 登录
call :run_cmd_with_input "%DV% auth login -u bob -p 123456"

:: 查看当前用户
call :run_cmd "%DV% auth whoami"

:: ============================================================
:: 4. 安全域管理测试 (bob 创建安全域)
:: ============================================================
call :section "安全域管理测试 (bob 创建)"

:: 创建安全域
call :run_cmd "%DV% domain create -n TestDomain1 --payer creator --desc 测试安全域1"
call :run_cmd "%DV% domain create -n TestDomain2 --payer user --desc 测试安全域2 --users alice"

:: 查看安全域列表
call :run_cmd "%DV% domain list"
call :run_cmd "%DV% domain list --status running"
call :run_cmd "%DV% domain list --format json"

:: 查看安全域详情
call :run_cmd "%DV% domain show TestDomain1"
call :run_cmd "%DV% domain show TestDomain1 --section info"
call :run_cmd "%DV% domain show TestDomain1 --section users"

:: 更新安全域
call :run_cmd "%DV% domain update TestDomain1 --desc 更新后的描述"

:: 添加可见用户
call :run_cmd "%DV% domain add-user TestDomain1 -u alice"

:: ============================================================
:: 5. 安全域实例测试 - alice 申请实例
:: ============================================================
call :section "安全域实例测试 - alice 申请实例"

:: 切换到 alice
%DV% auth logout >nul 2>&1
call :run_cmd_with_input "%DV% auth login -u alice -p 123456"

:: alice 创建实例 (需要 bob 审核)
call :run_cmd "%DV% instance create -d TestDomain1 -n TestInstance1 --duration 3 --disk E:\"

:: 查看实例列表
call :run_cmd "%DV% instance list"
call :run_cmd "%DV% instance list -d TestDomain1"

:: ============================================================
:: 6. 审核测试 - bob 审核 alice 的实例申请
:: ============================================================
call :section "审核测试 - bob 审核实例申请"

:: 切换到 bob
%DV% auth logout >nul 2>&1
call :run_cmd_with_input "%DV% auth login -u bob -p 123456"

:: 查看待审核列表
call :run_cmd "%DV% audit list"
call :run_cmd "%DV% audit list --type instance"

:: 获取实例ID并审核 (这里需要动态获取，简化处理)
:: 由于实例ID是动态生成的，我们用一个简化的方式
for /f "tokens=3" %%i in ('%DV% instance list -d TestDomain1 2^>nul ^| findstr /r "inst_"') do (
    set INSTANCE_ID=%%i
    goto :got_instance_id
)
:got_instance_id

if defined INSTANCE_ID (
    :: 去掉可能的省略号
    set INSTANCE_ID=!INSTANCE_ID:...=!
    echo [INFO] 找到实例ID: !INSTANCE_ID!
    
    :: 查看实例详情
    call :run_cmd "%DV% audit instance-detail !INSTANCE_ID!"
    
    :: 审核通过
    call :run_cmd "%DV% audit instance !INSTANCE_ID! --action approve"
) else (
    echo [WARNING] 未找到待审核的实例ID，跳过审核测试
)

:: ============================================================
:: 7. 实例操作测试 - alice 操作实例
:: ============================================================
call :section "实例操作测试 - alice 操作实例"

:: 切换到 alice
%DV% auth logout >nul 2>&1
call :run_cmd_with_input "%DV% auth login -u alice -p 123456"

:: 查看实例详情
call :run_cmd "%DV% instance show TestInstance1"

:: 启动实例
call :run_cmd "%DV% instance start TestInstance1"

:: 添加白名单
call :run_cmd "%DV% instance add-whitelist TestInstance1 --app notepad"
call :run_cmd "%DV% instance add-whitelist TestInstance1 --app excel"

:: 移除白名单
call :run_cmd "%DV% instance remove-whitelist TestInstance1 --app notepad"

:: ============================================================
:: 8. 消息中心测试
:: ============================================================
call :section "消息中心测试"

:: 查看消息列表
call :run_cmd "%DV% message list"
call :run_cmd "%DV% message list --filter unread"
call :run_cmd "%DV% message list --page 1 --size 5"

:: 标记所有已读
call :run_cmd "%DV% message read-all"

:: ============================================================
:: 9. 文件导出申请测试 (简化，不实际创建文件)
:: ============================================================
call :section "文件导出相关测试"

:: alice 申请导出 (这里会报错因为文件不存在，但测试命令解析)
echo [INFO] 测试导出申请命令格式 (预期会因文件不存在而失败)
%DV% instance export TestInstance1 -f D:\nonexistent.txt --reason 测试导出 2>&1
echo [INFO] 上述错误是预期的，继续测试...

:: ============================================================
:: 10. 安全域关闭测试
:: ============================================================
call :section "安全域关闭测试"

:: 切换到 bob 关闭安全域
%DV% auth logout >nul 2>&1
call :run_cmd_with_input "%DV% auth login -u bob -p 123456"

:: 关闭 TestDomain2
call :run_cmd "%DV% domain close TestDomain2 --force"

:: 查看关闭后的状态
call :run_cmd "%DV% domain list --status closed"

:: ============================================================
:: 11. 删除测试
:: ============================================================
call :section "删除测试"

:: 切换到 alice 删除实例
%DV% auth logout >nul 2>&1
call :run_cmd_with_input "%DV% auth login -u alice -p 123456"

:: 删除实例
call :run_cmd "%DV% instance delete TestInstance1 --force"

:: 切换到 bob
%DV% auth logout >nul 2>&1
call :run_cmd_with_input "%DV% auth login -u bob -p 123456"

:: 移除可见用户
call :run_cmd "%DV% domain remove-user TestDomain1 -u alice"

:: ============================================================
:: 12. 最终清理和登出
:: ============================================================
call :section "最终清理"

call :run_cmd "%DV% auth logout"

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
echo.
echo ────────────────────────────────────────────────────────────
echo   %~1
echo ────────────────────────────────────────────────────────────
exit /b

:run_cmd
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
    goto :show_stats
)
set /a PASSED+=1
echo [OK] 成功
exit /b

:run_cmd_with_input
set /a TOTAL+=1
set "CURRENT_CMD=%~1"
echo.
echo [%TOTAL%] 执行: %CURRENT_CMD% (带交互输入)
echo --------------------------------------------------------
if "%~3"=="" (
    echo %~2| %~1
) else (
    (echo %~2& echo %~3)| %~1
)
if !errorlevel! NEQ 0 (
    set /a FAILED+=1
    echo.
    echo [FAILED] 命令执行失败: %CURRENT_CMD%
    echo [ERROR] 错误码: !errorlevel!
    echo.
    echo 测试中止！
    goto :show_stats
)
set /a PASSED+=1
echo [OK] 成功
exit /b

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

:end
echo.
echo 按任意键退出...
pause >nul
exit /b
