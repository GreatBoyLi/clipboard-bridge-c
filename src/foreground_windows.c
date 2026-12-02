/* Windows 前台程序分类：按窗口类名和进程文件名判断是否为终端类程序。 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "foreground.h"
#include "terminal_apps.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

static cb_terminal_apps terminal_apps;
static int terminal_apps_loaded;
static HWND cached_window;
static int cached_result = 1;

static const char terminal_template[] =
    "# Clipboard Bridge: these programs count as terminals.\r\n"
    "# When one of them is in the foreground, Mac Cmd+C / Cmd+X / Cmd+V send\r\n"
    "# Ctrl+Insert / Shift+Delete / Shift+Insert (never interrupts a running command).\r\n"
    "# Other programs get Ctrl+C / Ctrl+X / Ctrl+V.\r\n"
    "#\r\n"
    "# Built in (no need to add): Windows Terminal, cmd, PowerShell, WSL, Git Bash,\r\n"
    "#   MobaXterm, Xshell, PuTTY, VS Code, Cursor, PyCharm, IntelliJ IDEA and other JetBrains IDEs.\r\n"
    "#\r\n"
    "# One program file name per line (.exe optional). Prefix with ! to remove a built-in entry.\r\n"
    "# Changes take effect after the bridge restarts.\r\n"
    "#\r\n"
    "# Examples:\r\n"
    "# termius.exe\r\n"
    "# !code.exe\r\n";

static int config_path(wchar_t *path, DWORD capacity, int create_directory)
{
    wchar_t base[MAX_PATH];
    DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return -1;
    if (swprintf(path, capacity, L"%ls\\ClipboardBridge", base) < 0) return -1;
    if (create_directory) (void)CreateDirectoryW(path, NULL);
    if (swprintf(path, capacity, L"%ls\\ClipboardBridge\\terminal-apps.txt", base) < 0) return -1;
    return 0;
}

static void write_template(const wchar_t *path)
{
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    (void)WriteFile(file, terminal_template, (DWORD)(sizeof(terminal_template) - 1), &written, NULL);
    CloseHandle(file);
}

void cb_foreground_init(void)
{
    if (terminal_apps_loaded) return;
    terminal_apps_loaded = 1;
    cb_terminal_defaults(&terminal_apps);
    wchar_t path[MAX_PATH + 64];
    if (config_path(path, MAX_PATH + 64, 1) != 0) return;
    FILE *file = _wfopen(path, L"rb");
    if (!file) {
        write_template(path);
        return;
    }
    char line[256];
    unsigned number = 0;
    while (fgets(line, (int)sizeof(line), file)) {
        ++number;
        if (cb_terminal_apply_line(&terminal_apps, line) != 0)
            fprintf(stderr, "terminal-apps.txt line %u ignored (invalid name).\n", number);
    }
    fclose(file);
}

/* 返回 1=终端类，0=其它；无法读取进程信息时返回 -1。 */
static int classify_window(HWND window)
{
    wchar_t cls[64];
    if (GetClassNameW(window, cls, 64) > 0 &&
        (wcscmp(cls, L"ConsoleWindowClass") == 0 ||
         wcscmp(cls, L"CASCADIA_HOSTING_WINDOW_CLASS") == 0)) return 1;
    DWORD pid = 0;
    (void)GetWindowThreadProcessId(window, &pid);
    if (pid == 0) return -1;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return -1;
    wchar_t image[MAX_PATH];
    DWORD size = MAX_PATH;
    BOOL ok = QueryFullProcessImageNameW(process, 0, image, &size);
    CloseHandle(process);
    if (!ok || size == 0) return -1;
    const wchar_t *base = wcsrchr(image, L'\\');
    base = base ? base + 1 : image;
    char narrow[CB_TERMINAL_NAME_MAX * 4];
    if (WideCharToMultiByte(CP_UTF8, 0, base, -1, narrow, (int)sizeof(narrow), NULL, NULL) <= 0) return -1;
    return cb_terminal_match(&terminal_apps, narrow) ? 1 : 0;
}

int cb_foreground_is_terminal(void)
{
    if (!terminal_apps_loaded) cb_foreground_init();
    HWND window = GetForegroundWindow();
    /* 切换窗口的瞬间可能没有前台窗口，沿用上一次结果。 */
    if (!window) return cached_result;
    if (window == cached_window) return cached_result;
    int kind = classify_window(window);
    cached_window = window;
    cached_result = kind < 0 ? 1 : kind;
    return cached_result;
}
