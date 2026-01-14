#include "cli/CommandParser.h"
#include "db/Database.h"
#include <iostream>
#include <locale>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

#ifdef _WIN32
int wmain(int /*argc*/, wchar_t* /*argv*/[]) {
    // Use UTF-8 console I/O to avoid mojibake for Chinese text
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    std::locale::global(std::locale(".UTF-8"));

    // Convert wide argv -> UTF-8 so downstream code consistently sees UTF-8
    int argc = 0;
    LPWSTR* wideArgv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> utf8Args;
    std::vector<char*> utf8Argv;
    if (wideArgv) {
        utf8Args.reserve(argc);
        utf8Argv.reserve(argc);
        for (int i = 0; i < argc; ++i) {
            int needed = WideCharToMultiByte(CP_UTF8, 0, wideArgv[i], -1, nullptr, 0, nullptr, nullptr);
            std::string utf8(needed ? needed - 1 : 0, '\0');
            if (needed > 0) {
                WideCharToMultiByte(CP_UTF8, 0, wideArgv[i], -1, utf8.data(), needed, nullptr, nullptr);
            }
            utf8Args.push_back(std::move(utf8));
        }
        LocalFree(wideArgv);

        for (auto& s : utf8Args) {
            utf8Argv.push_back(const_cast<char*>(s.c_str()));
        }
    }
#else
int main(int argc, char* argv[]) {
#endif
    // Initialize database connection
    Database& db = Database::getInstance();
    if (!db.open()) {
        std::cerr << u8"警告: 无法打开数据库，部分功能可能无法使用" << std::endl;
    }
    
    // Parse and execute command
    CommandParser parser(
#ifdef _WIN32
        static_cast<int>(utf8Argv.size()),
        utf8Argv.data()
#else
        argc, argv
#endif
    );
    int result = parser.execute();
    
    // Clean up
    db.close();
    
    return result;
}
