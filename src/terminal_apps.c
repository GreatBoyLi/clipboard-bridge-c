#include "terminal_apps.h"
#include <string.h>

static const char *const default_names[] = {
    /* 系统终端 */
    "windowsterminal", "wt", "openconsole", "conhost", "cmd", "powershell", "pwsh",
    "wsl", "wslhost", "bash",
    /* 第三方终端 */
    "mintty", "git-bash", "mobaxterm", "xshell", "putty", "kitty", "alacritty",
    "wezterm-gui", "tabby", "hyper", "terminus", "securecrt", "termius", "finalshell",
    /* VS Code 系编辑器 */
    "code", "code - insiders", "cursor", "windsurf", "vscodium", "trae",
    /* JetBrains 系编辑器 */
    "pycharm64", "pycharm", "idea64", "idea", "webstorm64", "clion64", "goland64",
    "rider64", "datagrip64", "phpstorm64", "rubymine64", "dataspell64", "rustrover64",
    "studio64",
};

/* 规范化：取文件名、转小写、去掉首尾空白和 .exe 后缀。成功返回 0。 */
static int normalize(const char *input, char out[CB_TERMINAL_NAME_MAX])
{
    const char *start = input;
    for (const char *p = input; *p; ++p)
        if (*p == '\\' || *p == '/') start = p + 1;
    while (*start == ' ' || *start == '\t') ++start;
    size_t len = strlen(start);
    while (len > 0 && (start[len - 1] == ' ' || start[len - 1] == '\t' ||
                       start[len - 1] == '\r' || start[len - 1] == '\n')) --len;
    if (len == 0 || len >= CB_TERMINAL_NAME_MAX) return -1;
    for (size_t i = 0; i < len; ++i) {
        char c = start[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        out[i] = c;
    }
    out[len] = '\0';
    if (len > 4 && strcmp(out + len - 4, ".exe") == 0) out[len - 4] = '\0';
    return out[0] ? 0 : -1;
}

static size_t find_name(const cb_terminal_apps *list, const char *name)
{
    for (size_t i = 0; i < list->count; ++i)
        if (strcmp(list->names[i], name) == 0) return i;
    return list->count;
}

static void add_name(cb_terminal_apps *list, const char *name)
{
    if (find_name(list, name) < list->count || list->count >= CB_TERMINAL_MAX) return;
    size_t len = strlen(name);
    memcpy(list->names[list->count], name, len + 1);
    list->count++;
}

static void remove_name(cb_terminal_apps *list, const char *name)
{
    size_t index = find_name(list, name);
    if (index >= list->count) return;
    list->count--;
    if (index != list->count) memcpy(list->names[index], list->names[list->count], CB_TERMINAL_NAME_MAX);
}

void cb_terminal_defaults(cb_terminal_apps *list)
{
    memset(list, 0, sizeof(*list));
    for (size_t i = 0; i < sizeof(default_names) / sizeof(default_names[0]); ++i) {
        char name[CB_TERMINAL_NAME_MAX];
        if (normalize(default_names[i], name) == 0) add_name(list, name);
    }
}

int cb_terminal_apply_line(cb_terminal_apps *list, const char *line)
{
    char buffer[256];
    size_t len = strlen(line);
    if (len >= sizeof(buffer)) return -1;
    memcpy(buffer, line, len + 1);
    char *hash = strchr(buffer, '#');
    if (hash) *hash = '\0';
    char *start = buffer;
    /* 跳过 UTF-8 BOM 和前导空白。 */
    if ((unsigned char)start[0] == 0xEF && (unsigned char)start[1] == 0xBB &&
        (unsigned char)start[2] == 0xBF) start += 3;
    while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') ++start;
    if (!*start) return 0;
    int remove = 0;
    if (*start == '!') { remove = 1; ++start; }
    char name[CB_TERMINAL_NAME_MAX];
    if (normalize(start, name) != 0) return -1;
    if (remove) remove_name(list, name);
    else add_name(list, name);
    return 0;
}

int cb_terminal_match(const cb_terminal_apps *list, const char *exe_name)
{
    char name[CB_TERMINAL_NAME_MAX];
    if (!exe_name || normalize(exe_name, name) != 0) return 0;
    return find_name(list, name) < list->count;
}
