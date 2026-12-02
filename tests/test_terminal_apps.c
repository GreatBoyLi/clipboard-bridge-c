#include "terminal_apps.h"
#include <assert.h>
#include <stdio.h>

/* 终端程序清单测试：纯逻辑，不读取前台窗口或配置文件。 */
int main(void)
{
    cb_terminal_apps list;
    cb_terminal_defaults(&list);
    /* 内置：系统终端、第三方终端、VS Code / JetBrains 系编辑器；大小写、路径、.exe 均可。 */
    assert(cb_terminal_match(&list, "WindowsTerminal.exe"));
    assert(cb_terminal_match(&list, "C:\\Windows\\System32\\cmd.exe"));
    assert(cb_terminal_match(&list, "powershell.EXE"));
    assert(cb_terminal_match(&list, "pwsh"));
    assert(cb_terminal_match(&list, "mintty.exe"));
    assert(cb_terminal_match(&list, "MobaXterm.exe"));
    assert(cb_terminal_match(&list, "Code.exe"));
    assert(cb_terminal_match(&list, "Cursor.exe"));
    assert(cb_terminal_match(&list, "pycharm64.exe"));
    assert(cb_terminal_match(&list, "idea64.exe"));
    /* 普通程序不算终端。 */
    assert(!cb_terminal_match(&list, "WeChat.exe"));
    assert(!cb_terminal_match(&list, "chrome.exe"));
    assert(!cb_terminal_match(&list, "explorer.exe"));
    assert(!cb_terminal_match(&list, "WINWORD.EXE"));
    assert(!cb_terminal_match(&list, ""));
    assert(!cb_terminal_match(&list, NULL));

    /* 配置文件：添加、移除、注释、BOM 与 Windows 换行。 */
    assert(cb_terminal_apply_line(&list, "\xEF\xBB\xBF# 注释\r\n") == 0);
    assert(cb_terminal_apply_line(&list, "\r\n") == 0);
    assert(cb_terminal_apply_line(&list, "Notepad++.exe  # 也当终端\r\n") == 0);
    assert(cb_terminal_match(&list, "notepad++.exe"));
    assert(cb_terminal_apply_line(&list, "!code.exe\r\n") == 0);
    assert(!cb_terminal_match(&list, "Code.exe"));
    assert(cb_terminal_apply_line(&list, "!") < 0);
    puts("Terminal application list tests passed");
    return 0;
}
