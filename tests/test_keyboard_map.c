#include "keyboard_map.h"
#include <assert.h>
#include <stdio.h>

/* 纯逻辑测试，不创建全局事件监听，也不修改系统剪贴板。 */
static cb_key_result tap(cb_key_state *s, uint16_t key, unsigned mods, cb_key_result *up)
{
    cb_key_result down = cb_key_process(s, CB_KEY_DOWN, key, mods);
    cb_key_result released = cb_key_process(s, CB_KEY_UP, key, mods);
    if (up) *up = released;
    return down;
}

int main(void)
{
    cb_key_state s;
    cb_key_result r, up;
    cb_key_reset(&s, 0);
    assert(cb_key_base_mods(CB_MOD_OPTION) == CB_MOD_COMMAND);
    assert(cb_key_base_mods(CB_MOD_COMMAND) == CB_MOD_CONTROL);
    assert(cb_key_base_mods(CB_MOD_CONTROL | CB_MOD_SHIFT) ==
           (CB_MOD_CONTROL | CB_MOD_SHIFT));

    /* ⌘C 按 Ctrl+Insert，抬起后不发送 Alt，避免菜单抢走焦点。 */
    r = cb_key_process(&s, CB_KEY_DOWN, CB_MAC_C, CB_MOD_COMMAND);
    assert(r.key == CB_MAC_INSERT && r.before == CB_MOD_CONTROL);
    r = cb_key_process(&s, CB_KEY_UP, CB_MAC_C, CB_MOD_COMMAND);
    assert(r.key == CB_MAC_INSERT && r.before == CB_MOD_CONTROL);
    assert(r.after == 0);

    /* 先松开 Command，也不能改变 C 的释放目标或提前松开 Ctrl。 */
    r = cb_key_process(&s, CB_KEY_DOWN, CB_MAC_C, CB_MOD_COMMAND);
    r = cb_key_process(&s, CB_KEY_FLAGS, 55, 0);
    assert(r.before == CB_MOD_CONTROL);
    r = cb_key_process(&s, CB_KEY_UP, CB_MAC_C, 0);
    assert(r.key == CB_MAC_INSERT && r.after == 0);

    /* Control+C 不转换，不影响终端中断。 */
    r = cb_key_process(&s, CB_KEY_DOWN, CB_MAC_C, CB_MOD_CONTROL);
    assert(r.key == CB_MAC_C && r.before == CB_MOD_CONTROL);
    cb_key_process(&s, CB_KEY_UP, CB_MAC_C, 0);

    r = tap(&s, CB_MAC_Z, CB_MOD_COMMAND, NULL);
    assert(r.key == CB_MAC_Z && r.before == CB_MOD_CONTROL);
    r = tap(&s, CB_MAC_Z, CB_MOD_COMMAND | CB_MOD_SHIFT, NULL);
    assert(r.key == CB_MAC_Y && r.before == CB_MOD_CONTROL);

    /* 粘贴需要 ACK 后执行，不能立刻向 Moonlight 转发 V。 */
    r = cb_key_process(&s, CB_KEY_DOWN, CB_MAC_V, CB_MOD_COMMAND);
    assert(r.suppress && r.paste_request);
    r = cb_key_process(&s, CB_KEY_DOWN, CB_MAC_V, CB_MOD_COMMAND);
    assert(r.suppress && !r.paste_request);
    r = cb_key_process(&s, CB_KEY_UP, CB_MAC_V, 0);
    assert(r.suppress && !r.paste_request && r.after == 0);

    /* 没有例外规则的 Command 组合默认都按 Ctrl：⌘B、⌘W、⌘1~9、⇧⌘N。 */
    r = tap(&s, 11, CB_MOD_COMMAND, &up);
    assert(r.key == 11 && r.before == CB_MOD_CONTROL && up.after == 0);
    r = tap(&s, CB_MAC_W, CB_MOD_COMMAND, NULL);
    assert(r.key == CB_MAC_W && r.before == CB_MOD_CONTROL);
    r = tap(&s, 18, CB_MOD_COMMAND, NULL);
    assert(r.key == 18 && r.before == CB_MOD_CONTROL);
    r = tap(&s, 25, CB_MOD_COMMAND, NULL);
    assert(r.key == 25 && r.before == CB_MOD_CONTROL);
    r = tap(&s, CB_MAC_N, CB_MOD_COMMAND | CB_MOD_SHIFT, NULL);
    assert(r.key == CB_MAC_N && r.before == (CB_MOD_CONTROL | CB_MOD_SHIFT));
    /* ⌃⌘ 组合为 Ctrl+Alt。 */
    r = tap(&s, CB_MAC_C, CB_MOD_COMMAND | CB_MOD_CONTROL, NULL);
    assert(r.key == CB_MAC_C && r.before == (CB_MOD_OPTION | CB_MOD_CONTROL));

    cb_key_reset(&s, 1);
    r = tap(&s, CB_MAC_Z, CB_MOD_COMMAND | CB_MOD_SHIFT, NULL);
    assert(r.key == CB_MAC_Z && r.before == (CB_MOD_CONTROL | CB_MOD_SHIFT));

    /* 单独按 Command 不发送任何键。 */
    cb_key_reset(&s, 0);
    r = cb_key_process(&s, CB_KEY_FLAGS, 55, CB_MOD_COMMAND);
    assert(r.before == 0 && !r.win_tap);
    r = cb_key_process(&s, CB_KEY_FLAGS, 55, 0);
    assert(r.after == 0 && !r.win_tap);

    /* Command+Tab 整段保持 Alt，切换栏中的方向键也随 Alt 发送。 */
    cb_key_process(&s, CB_KEY_FLAGS, 55, CB_MOD_COMMAND);
    r = cb_key_process(&s, CB_KEY_DOWN, CB_MAC_TAB, CB_MOD_COMMAND);
    assert(r.before == CB_MOD_OPTION);
    r = cb_key_process(&s, CB_KEY_UP, CB_MAC_TAB, CB_MOD_COMMAND);
    assert(r.after == CB_MOD_OPTION);
    r = tap(&s, CB_MAC_LEFT, CB_MOD_COMMAND, NULL);
    assert(r.key == CB_MAC_LEFT && r.before == CB_MOD_OPTION);
    r = cb_key_process(&s, CB_KEY_FLAGS, 55, 0);
    assert(!r.win_tap && r.after == 0);

    /* 例外：⌘Q→Alt+F4，⌘`→Alt+Esc，⌘M / ⌘H→最小化。 */
    cb_key_reset(&s, 0);
    r = tap(&s, CB_MAC_Q, CB_MOD_COMMAND, NULL);
    assert(r.key == CB_MAC_F4 && r.before == CB_MOD_OPTION);
    r = tap(&s, CB_MAC_GRAVE, CB_MOD_COMMAND, NULL);
    assert(r.key == CB_MAC_ESCAPE && r.before == CB_MOD_OPTION);
    r = cb_key_process(&s, CB_KEY_DOWN, CB_MAC_M, CB_MOD_COMMAND);
    assert(r.suppress && r.macro == CB_MACRO_MINIMIZE && r.before == 0);
    r = cb_key_process(&s, CB_KEY_DOWN, CB_MAC_M, CB_MOD_COMMAND);
    assert(r.suppress && r.macro == 0); /* 按住重复不会连续最小化 */
    r = cb_key_process(&s, CB_KEY_UP, CB_MAC_M, CB_MOD_COMMAND);
    assert(r.suppress && r.macro == 0);
    r = tap(&s, CB_MAC_H, CB_MOD_COMMAND, NULL);
    assert(r.macro == CB_MACRO_MINIMIZE);

    /* 文字编辑：⌘←/→/↑/↓、加 Shift 时边移动边选中。 */
    r = tap(&s, CB_MAC_LEFT, CB_MOD_COMMAND, NULL);
    assert(r.key == CB_MAC_HOME && r.before == 0);
    r = tap(&s, CB_MAC_RIGHT, CB_MOD_COMMAND | CB_MOD_SHIFT, NULL);
    assert(r.key == CB_MAC_END && r.before == CB_MOD_SHIFT);
    r = tap(&s, CB_MAC_UP, CB_MOD_COMMAND, NULL);
    assert(r.key == CB_MAC_HOME && r.before == CB_MOD_CONTROL);
    r = tap(&s, CB_MAC_DOWN, CB_MOD_COMMAND | CB_MOD_SHIFT, NULL);
    assert(r.key == CB_MAC_END && r.before == (CB_MOD_CONTROL | CB_MOD_SHIFT));
    r = cb_key_process(&s, CB_KEY_DOWN, CB_MAC_BACKSPACE, CB_MOD_COMMAND);
    assert(r.suppress && r.macro == CB_MACRO_DELETE_LINE_START);
    r = cb_key_process(&s, CB_KEY_DOWN, CB_MAC_BACKSPACE, CB_MOD_COMMAND);
    assert(r.macro == CB_MACRO_DELETE_LINE_START); /* 按住持续删除 */
    cb_key_process(&s, CB_KEY_UP, CB_MAC_BACKSPACE, CB_MOD_COMMAND);
    r = tap(&s, CB_MAC_FWD_DELETE, CB_MOD_COMMAND, NULL);
    assert(r.macro == CB_MACRO_DELETE_LINE_END);
    cb_key_process(&s, CB_KEY_FLAGS, 55, 0);

    /* Option：单按为 Win；⌥ + 普通键为 Win 组合；⌥ + 方向键 / ⌫ 为按单词操作。 */
    cb_key_reset(&s, 0);
    r = cb_key_process(&s, CB_KEY_FLAGS, 58, CB_MOD_OPTION);
    assert(r.before == 0);
    r = cb_key_process(&s, CB_KEY_FLAGS, 58, 0);
    assert(r.win_tap && r.after == 0);
    cb_key_process(&s, CB_KEY_FLAGS, 58, CB_MOD_OPTION);
    r = tap(&s, CB_MAC_E, CB_MOD_OPTION, &up);
    assert(r.key == CB_MAC_E && r.before == CB_MOD_COMMAND && up.after == CB_MOD_COMMAND);
    r = cb_key_process(&s, CB_KEY_FLAGS, 58, 0);
    assert(!r.win_tap && r.after == 0);
    cb_key_process(&s, CB_KEY_FLAGS, 58, CB_MOD_OPTION);
    r = tap(&s, CB_MAC_LEFT, CB_MOD_OPTION, &up);
    assert(r.key == CB_MAC_LEFT && r.before == CB_MOD_CONTROL && up.after == 0);
    r = tap(&s, CB_MAC_RIGHT, CB_MOD_OPTION | CB_MOD_SHIFT, NULL);
    assert(r.key == CB_MAC_RIGHT && r.before == (CB_MOD_CONTROL | CB_MOD_SHIFT));
    r = tap(&s, CB_MAC_BACKSPACE, CB_MOD_OPTION, NULL);
    assert(r.key == CB_MAC_BACKSPACE && r.before == CB_MOD_CONTROL);
    r = cb_key_process(&s, CB_KEY_FLAGS, 58, 0);
    assert(!r.win_tap); /* 用过组合后松开 Option 不打开开始菜单 */

    /* ⌃⌥ + 方向键为窗口分屏（Win + 方向键）。 */
    r = tap(&s, CB_MAC_LEFT, CB_MOD_CONTROL | CB_MOD_OPTION, NULL);
    assert(r.key == CB_MAC_LEFT && r.before == CB_MOD_COMMAND);
    r = tap(&s, CB_MAC_UP, CB_MOD_CONTROL | CB_MOD_OPTION | CB_MOD_SHIFT, NULL);
    assert(r.key == CB_MAC_UP && r.before == (CB_MOD_COMMAND | CB_MOD_SHIFT));

    /* ⌃↑ 为任务视图（Win+Tab），⌃←/→ 切换虚拟桌面（Win+Ctrl+←/→）。 */
    cb_key_reset(&s, 0);
    cb_key_process(&s, CB_KEY_FLAGS, 59, CB_MOD_CONTROL);
    r = tap(&s, CB_MAC_UP, CB_MOD_CONTROL, &up);
    assert(r.key == CB_MAC_TAB && r.before == CB_MOD_COMMAND && up.after == CB_MOD_CONTROL);
    r = tap(&s, CB_MAC_RIGHT, CB_MOD_CONTROL, NULL);
    assert(r.key == CB_MAC_RIGHT && r.before == (CB_MOD_COMMAND | CB_MOD_CONTROL));
    r = tap(&s, CB_MAC_DOWN, CB_MOD_CONTROL, NULL);
    assert(r.key == CB_MAC_DOWN && r.before == CB_MOD_CONTROL);
    /* 复制剪切按 Windows 前台类别选择组合。 */
    cb_key_reset(&s, 0);
    s.clipboard_mode = CB_CLIP_UNKNOWN;
    r = tap(&s, CB_MAC_C, CB_MOD_COMMAND, NULL);
    assert(r.key == CB_MAC_INSERT && r.before == CB_MOD_CONTROL);
    r = tap(&s, CB_MAC_X, CB_MOD_COMMAND, NULL);
    assert(r.key == CB_MAC_X && r.before == CB_MOD_CONTROL); /* 未知时不用 Shift+Delete */
    s.clipboard_mode = CB_CLIP_TERMINAL;
    r = tap(&s, CB_MAC_C, CB_MOD_COMMAND, NULL);
    assert(r.key == CB_MAC_INSERT && r.before == CB_MOD_CONTROL);
    r = tap(&s, CB_MAC_X, CB_MOD_COMMAND, NULL);
    assert(r.key == CB_MAC_FWD_DELETE && r.before == CB_MOD_SHIFT);
    s.clipboard_mode = CB_CLIP_STANDARD;
    r = tap(&s, CB_MAC_C, CB_MOD_COMMAND, NULL);
    assert(r.key == CB_MAC_C && r.before == CB_MOD_CONTROL);
    r = tap(&s, CB_MAC_X, CB_MOD_COMMAND, NULL);
    assert(r.key == CB_MAC_X && r.before == CB_MOD_CONTROL);
    r = cb_key_process(&s, CB_KEY_DOWN, CB_MAC_V, CB_MOD_COMMAND);
    assert(r.suppress && r.paste_request); /* 粘贴组合在执行时按前台类别决定 */
    cb_key_process(&s, CB_KEY_UP, CB_MAC_V, CB_MOD_COMMAND);
    puts("Keyboard mapping tests passed");
    return 0;
}
