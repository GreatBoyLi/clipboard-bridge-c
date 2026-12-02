#include "mac_hotkeys.h"
#include "keyboard_map.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

/* 配置文件解析测试：纯逻辑，不读写真实配置。 */
int main(void)
{
    cb_mac_hotkeys list;
    uint16_t key = 0;
    unsigned mods = 0;
    cb_hotkeys_defaults(&list);
    assert(cb_hotkeys_find(&list, CB_MAC_SPACE, CB_MOD_COMMAND));
    assert(cb_hotkeys_find(&list, CB_MAC_A, CB_MOD_OPTION));
    assert(cb_hotkeys_find(&list, CB_MAC_4, CB_MOD_COMMAND | CB_MOD_SHIFT));
    const cb_mac_hotkey *wechat = cb_hotkeys_find(&list, CB_MAC_W, CB_MOD_COMMAND | CB_MOD_SHIFT);
    assert(wechat && strcmp(wechat->bundle, "com.tencent.xinWeChat") == 0);
    const cb_mac_hotkey *qq = cb_hotkeys_find(&list, CB_MAC_E, CB_MOD_COMMAND | CB_MOD_SHIFT);
    assert(qq && strcmp(qq->bundle, "com.tencent.qq") == 0);
    /* ⌘W（不带 Shift）不在清单中，仍发给 Windows。 */
    assert(!cb_hotkeys_find(&list, CB_MAC_W, CB_MOD_COMMAND));

    /* 组合键写法：英文名、符号、大小写都可以。 */
    assert(cb_hotkey_parse_combo("shift+cmd+4", &key, &mods) == 0);
    assert(key == CB_MAC_4 && mods == (CB_MOD_SHIFT | CB_MOD_COMMAND));
    assert(cb_hotkey_parse_combo("\xE2\x8C\xA5" "A", &key, &mods) == 0); /* ⌥A */
    assert(key == CB_MAC_A && mods == CB_MOD_OPTION);
    assert(cb_hotkey_parse_combo("\xE2\x87\xA7\xE2\x8C\x98" "e", &key, &mods) == 0); /* ⇧⌘e */
    assert(key == CB_MAC_E && mods == (CB_MOD_SHIFT | CB_MOD_COMMAND));
    assert(cb_hotkey_parse_combo("Ctrl+Option+F12", &key, &mods) == 0);
    assert(key == 111 && mods == (CB_MOD_CONTROL | CB_MOD_OPTION));
    assert(cb_hotkey_parse_combo("cmd+space", &key, &mods) == 0 && key == CB_MAC_SPACE);
    assert(cb_hotkey_parse_combo("cmd+=", &key, &mods) == 0 && key == 24);
    assert(cb_hotkey_parse_combo("cmd+", &key, &mods) < 0);
    assert(cb_hotkey_parse_combo("cmd+a+b", &key, &mods) < 0);
    assert(cb_hotkey_parse_combo("cmd+unknown", &key, &mods) < 0);

    /* 配置行：新增、打开应用、取消默认、注释与非法行。 */
    assert(cb_hotkeys_apply_line(&list, "# 注释\n") == 0);
    assert(cb_hotkeys_apply_line(&list, "   \n") == 0);
    assert(cb_hotkeys_apply_line(&list, "ctrl+cmd+a\n") == 0);
    assert(cb_hotkeys_find(&list, CB_MAC_A, CB_MOD_CONTROL | CB_MOD_COMMAND));
    assert(cb_hotkeys_apply_line(&list, "shift+cmd+d = com.tencent.WeWorkMac  # 企业微信\r\n") == 0);
    const cb_mac_hotkey *wework = cb_hotkeys_find(&list, 2, CB_MOD_SHIFT | CB_MOD_COMMAND);
    assert(wework && strcmp(wework->bundle, "com.tencent.WeWorkMac") == 0);
    assert(cb_hotkeys_apply_line(&list, "!opt+a") == 0);
    assert(!cb_hotkeys_find(&list, CB_MAC_A, CB_MOD_OPTION));
    assert(cb_hotkeys_apply_line(&list, "cmd+= = com.example.app") == 0);
    assert(cb_hotkeys_apply_line(&list, "a") < 0);              /* 必须带修饰键 */
    assert(cb_hotkeys_apply_line(&list, "cmd+k = bad id!") < 0); /* 非法 Bundle ID */
    assert(cb_hotkeys_apply_line(&list, "nonsense") < 0);
    puts("Mac hotkey configuration tests passed");
    return 0;
}
