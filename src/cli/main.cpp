/**
 * @file  main.cpp
 * @brief visipilot 进程入口：所有解析与子命令实现都在 `cli_app.cpp`（Step 12）。
 */

#include "cli/cli_app.h"

int main(int argc, char* argv[])
{
  return visipilot::cli::run_cli(argc, argv);
}
