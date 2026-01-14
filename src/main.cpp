#include "cli/CommandParser.h"
#include "db/Database.h"
#include <iostream>

int main(int argc, char* argv[]) {
    // Initialize database connection
    Database& db = Database::getInstance();
    if (!db.open()) {
        std::cerr << "警告: 无法打开数据库，部分功能可能无法使用。" << std::endl;
    }
    
    // Parse and execute command
    CommandParser parser(argc, argv);
    int result = parser.execute();
    
    // Clean up
    db.close();
    
    return result;
}
