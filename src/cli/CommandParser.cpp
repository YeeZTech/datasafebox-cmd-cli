#include "CommandParser.h"
#include "AuthCommands.h"
#include "DomainCommands.h"
#include "InstanceCommands.h"
#include "AuditCommands.h"
#include "MessageCommands.h"
#include "DbCommands.h"
#include "utils/TablePrinter.h"
#include <iostream>

CommandParser::CommandParser(int argc, char* argv[]) {
    parseArgs(argc, argv);
}

void CommandParser::parseArgs(int argc, char* argv[]) {
    // Store all arguments
    for (int i = 1; i < argc; ++i) {
        m_args.push_back(argv[i]);
    }
    
    // Parse command group and action
    size_t argIndex = 0;
    
    // Check for global options first
    while (argIndex < m_args.size()) {
        const std::string& arg = m_args[argIndex];
        
        if (arg == "-h" || arg == "--help") {
            m_options.help = true;
            ++argIndex;
        } else if (arg == "-v" || arg == "--version") {
            printVersion();
            exit(0);
        } else if (arg == "--no-color") {
            m_options.noColor = true;
            ++argIndex;
        } else if (arg == "-q" || arg == "--quiet") {
            m_options.quiet = true;
            ++argIndex;
        } else if (arg == "--debug") {
            m_options.debug = true;
            ++argIndex;
        } else if (arg == "--force") {
            m_options.force = true;
            ++argIndex;
        } else if (arg == "--format" && argIndex + 1 < m_args.size()) {
            m_options.format = m_args[++argIndex];
            ++argIndex;
        } else if (arg[0] != '-') {
            break;  // Not an option, must be command group
        } else {
            ++argIndex;  // Skip unknown option at this level
        }
    }
    
    // Get command group
    if (argIndex < m_args.size() && m_args[argIndex][0] != '-') {
        m_commandGroup = m_args[argIndex++];
    }
    
    // Get action
    if (argIndex < m_args.size() && m_args[argIndex][0] != '-') {
        m_action = m_args[argIndex++];
    }
    
    // Parse remaining arguments as options or positional args
    while (argIndex < m_args.size()) {
        const std::string& arg = m_args[argIndex];
        
        if (arg == "-h" || arg == "--help") {
            m_options.help = true;
        } else if (arg == "--force") {
            m_options.force = true;
        } else if (arg == "--format" && argIndex + 1 < m_args.size()) {
            m_options.format = m_args[++argIndex];
            m_options.options["format"] = m_options.format;
        } else if (arg.rfind("--format=", 0) == 0) {
            m_options.format = arg.substr(std::string("--format=").size());
            m_options.options["format"] = m_options.format;
        } else if (arg.length() >= 2 && arg[0] == '-' && arg[1] == '-') {
            // Long option
            std::string key = arg.substr(2);
            size_t eqPos = key.find('=');
            if (eqPos != std::string::npos) {
                m_options.options[key.substr(0, eqPos)] = key.substr(eqPos + 1);
            } else if (argIndex + 1 < m_args.size() && m_args[argIndex + 1][0] != '-') {
                m_options.options[key] = m_args[++argIndex];
            } else {
                m_options.options[key] = "true";
            }
        } else if (arg.length() >= 2 && arg[0] == '-') {
            // Short option
            char key = arg[1];
            std::string keyStr(1, key);
            if (arg.length() > 2) {
                m_options.options[keyStr] = arg.substr(2);
            } else if (argIndex + 1 < m_args.size() && m_args[argIndex + 1][0] != '-') {
                m_options.options[keyStr] = m_args[++argIndex];
            } else {
                m_options.options[keyStr] = "true";
            }
        } else {
            // Positional argument
            m_options.positionalArgs.push_back(arg);
        }
        ++argIndex;
    }
}

int CommandParser::execute() {
    if (m_commandGroup.empty()) {
        printHelp();
        return 0;
    }
    
    if (m_commandGroup == "auth") {
        return AuthCommands::execute(m_action, m_options);
    } else if (m_commandGroup == "domain") {
        return DomainCommands::execute(m_action, m_options);
    } else if (m_commandGroup == "instance") {
        return InstanceCommands::execute(m_action, m_options);
    } else if (m_commandGroup == "audit") {
        return AuditCommands::execute(m_action, m_options);
    } else if (m_commandGroup == "message") {
        return MessageCommands::execute(m_action, m_options);
    } else if (m_commandGroup == "db") {
        return DbCommands::execute(m_action, m_options);
    } else {
        Output::printError("未知命令组: " + m_commandGroup);
        printHelp();
        return 1;
    }
}

void CommandParser::printHelp() const {
    std::cout << "数据安全柜命令行工具 (dv) v1.0.0" << std::endl;
    std::cout << std::endl;
    std::cout << "用法: dv <子命令组> <操作> [参数] [选项]" << std::endl;
    std::cout << std::endl;
    std::cout << "子命令组:" << std::endl;
    std::cout << "  auth      用户认证相关" << std::endl;
    std::cout << "  domain    安全域管理" << std::endl;
    std::cout << "  instance  安全域实例管理" << std::endl;
    std::cout << "  audit     审核相关" << std::endl;
    std::cout << "  message   消息中心" << std::endl;
    std::cout << "  db        数据库调试" << std::endl;
    std::cout << std::endl;
    std::cout << "全局选项:" << std::endl;
    std::cout << "  -h, --help      显示帮助信息" << std::endl;
    std::cout << "  -v, --version   显示版本信息" << std::endl;
    std::cout << "  --format <格式> 输出格式: table (默认), json" << std::endl;
    std::cout << "  --no-color      禁用彩色输出" << std::endl;
    std::cout << "  -q, --quiet     静默模式" << std::endl;
    std::cout << "  --debug         调试模式" << std::endl;
    std::cout << std::endl;
    std::cout << "使用 'dv <子命令组> --help' 查看子命令详情" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv auth login -u admin -p password" << std::endl;
    std::cout << "  dv domain list" << std::endl;
    std::cout << "  dv instance create -d \"研发数据域\" -n \"开发实例1\" --duration 3 --disk /data/safebox" << std::endl;
}

void CommandParser::printVersion() const {
    std::cout << "dv version 1.0.0" << std::endl;
}
