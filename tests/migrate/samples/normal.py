"""正常脚本：迁移工具不应报告任何问题。"""

from visipilot import *

settings = Settings()
screen = Screen()
screen.click("button.png")


def repeat(times):
    for _ in range(times):
        screen.wait("done.png", 1.0)
    return times // 2


print("ok")
kind = type("text")
