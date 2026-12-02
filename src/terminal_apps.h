#ifndef CB_TERMINAL_APPS_H
#define CB_TERMINAL_APPS_H
#include <stddef.h>

/*
 * 「终端类」程序清单（按 Windows 可执行文件名匹配，不区分大小写，可省略 .exe）。
 * 这些程序在前台时，Mac 的 ⌘C / ⌘X / ⌘V 发送 Ctrl+Insert / Shift+Delete / Shift+Insert，
 * 不会中断终端里的程序；其它程序发送 Ctrl+C / Ctrl+X / Ctrl+V。纯 C，可单独测试。
 */
#define CB_TERMINAL_MAX 96
#define CB_TERMINAL_NAME_MAX 64

typedef struct {
    char names[CB_TERMINAL_MAX][CB_TERMINAL_NAME_MAX];
    size_t count;
} cb_terminal_apps;

/* 内置默认：系统终端、第三方终端、VS Code / JetBrains 系编辑器。 */
void cb_terminal_defaults(cb_terminal_apps *list);

/*
 * 应用配置文件的一行：
 *   程序名      加入清单（例如 putty.exe）
 *   !程序名     从清单移除
 *   # 开头为注释，空行忽略。
 * 返回 0 表示已应用或可忽略，-1 表示格式错误。
 */
int cb_terminal_apply_line(cb_terminal_apps *list, const char *line);

/* exe_name 可以是完整路径或文件名；匹配返回 1，否则返回 0。 */
int cb_terminal_match(const cb_terminal_apps *list, const char *exe_name);

#endif
