#ifndef CB_MAC_HOTKEYS_H
#define CB_MAC_HOTKEYS_H
#include <stddef.h>
#include <stdint.h>

/*
 * 在 Moonlight 里按下时不发给 Windows、交给 Mac 处理的快捷键清单。
 * bundle 为空：把快捷键原样交给 macOS（Spotlight、截图软件等全局快捷键）；
 * bundle 非空：直接打开并切到该 Mac 应用。
 * 修饰键使用 keyboard_map.h 中的物理修饰键位（CB_MOD_*）。纯 C，可单独测试。
 */
#define CB_HOTKEY_MAX 32
#define CB_HOTKEY_BUNDLE_MAX 128

typedef struct {
    uint16_t key;
    unsigned mods;
    char bundle[CB_HOTKEY_BUNDLE_MAX];
} cb_mac_hotkey;

typedef struct {
    cb_mac_hotkey items[CB_HOTKEY_MAX];
    size_t count;
} cb_mac_hotkeys;

/* 写入内置默认：⌘Space、⌥A、⇧⌘3/4/5、⇧⌘W（微信）、⇧⌘E（QQ）。 */
void cb_hotkeys_defaults(cb_mac_hotkeys *list);

/* 解析组合键文本，例如 "shift+cmd+4"、"⌥A"、"cmd+space"；成功返回 0。 */
int cb_hotkey_parse_combo(const char *text, uint16_t *key, unsigned *mods);

/*
 * 应用配置文件的一行：
 *   组合键                -> 交给 macOS
 *   组合键 = 应用 Bundle ID -> 打开该 Mac 应用
 *   !组合键               -> 取消该组合（改为发给 Windows）
 *   # 开头为注释，空行忽略。
 * 返回 0 表示已应用或可忽略，-1 表示格式错误。
 */
int cb_hotkeys_apply_line(cb_mac_hotkeys *list, const char *line);

/* 查找完全匹配的组合；未找到返回 NULL。 */
const cb_mac_hotkey *cb_hotkeys_find(const cb_mac_hotkeys *list, uint16_t key, unsigned mods);

#endif
