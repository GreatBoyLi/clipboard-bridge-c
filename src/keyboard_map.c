#include "keyboard_map.h"
#include <string.h>

void cb_key_reset(cb_key_state *s, int redo_shift_z)
{
    memset(s, 0, sizeof(*s));
    s->redo_shift_z = redo_shift_z;
}

unsigned cb_key_base_mods(unsigned physical)
{
    unsigned result = physical & (CB_MOD_CONTROL | CB_MOD_SHIFT);
    if (physical & CB_MOD_OPTION) result |= CB_MOD_COMMAND;
    if (physical & CB_MOD_COMMAND) result |= CB_MOD_CONTROL;
    return result;
}

unsigned cb_key_desired_mods(const cb_key_state *s)
{
    /* 特殊组合按住期间维持其目标修饰键，不受其它修饰键先松开影响。 */
    for (unsigned i = 0; i < CB_KEY_COUNT; ++i)
        if (s->held[i].down && s->held[i].special) return s->held[i].forced;
    unsigned mods = s->raw_mods & (CB_MOD_CONTROL | CB_MOD_SHIFT);
    /* Option 仅在已经用于普通组合后才保持 Win，单按释放时才补一次 Win。 */
    if ((s->raw_mods & CB_MOD_OPTION) && s->option_win) mods |= CB_MOD_COMMAND;
    /* ⌘Tab 窗口切换期间整段保持 Alt，切换栏才不会提前关闭。 */
    if ((s->raw_mods & CB_MOD_COMMAND) && s->command_mode == CB_CMD_ALT) mods |= CB_MOD_OPTION;
    return mods;
}

static int is_arrow(uint16_t key)
{
    return key == CB_MAC_LEFT || key == CB_MAC_RIGHT || key == CB_MAC_UP || key == CB_MAC_DOWN;
}

/* 设置一次固定目标：按下时决定输出键与修饰键，抬起沿用同一目标。 */
static void set_special(cb_held_key *held, uint16_t output, unsigned forced)
{
    held->special = 1;
    held->output = output;
    held->forced = forced;
}

static void set_macro(cb_held_key *held, int macro)
{
    held->suppress = 1;
    held->macro = (unsigned char)macro;
}

/* Command 组合：除下列例外，默认全部映射为 Ctrl。 */
static void command_rule(cb_key_state *s, cb_held_key *held, uint16_t key, unsigned physical)
{
    unsigned shift = physical & CB_MOD_SHIFT;
    unsigned others = physical & ~(CB_MOD_COMMAND | CB_MOD_SHIFT);
    if (!others) {
        if (!shift && key == CB_MAC_V) {
            /* 粘贴需等待 Mac 新内容同步确认后才执行。 */
            held->suppress = 1;
            return;
        }
        if (!shift && key == CB_MAC_C) {
            /* 终端（及未知）用 Ctrl+Insert，不会中断正在运行的命令；其它程序用 Ctrl+C。 */
            if (s->clipboard_mode == CB_CLIP_STANDARD) set_special(held, CB_MAC_C, CB_MOD_CONTROL);
            else set_special(held, CB_MAC_INSERT, CB_MOD_CONTROL);
            return;
        }
        if (!shift && key == CB_MAC_X) {
            /* 只有明确是终端时才用 Shift+Delete；未知时保持 Ctrl+X，
             * 避免在资源管理器里变成「永久删除」。 */
            if (s->clipboard_mode == CB_CLIP_TERMINAL) set_special(held, CB_MAC_FWD_DELETE, CB_MOD_SHIFT);
            else set_special(held, CB_MAC_X, CB_MOD_CONTROL);
            return;
        }
        if (shift && key == CB_MAC_Z) {
            set_special(held, s->redo_shift_z ? CB_MAC_Z : CB_MAC_Y,
                CB_MOD_CONTROL | (s->redo_shift_z ? CB_MOD_SHIFT : 0));
            return;
        }
        if (!shift && key == CB_MAC_Q) { set_special(held, CB_MAC_F4, CB_MOD_OPTION); return; }
        if (!shift && (key == CB_MAC_M || key == CB_MAC_H)) { set_macro(held, CB_MACRO_MINIMIZE); return; }
        if (key == CB_MAC_GRAVE) { set_special(held, CB_MAC_ESCAPE, CB_MOD_OPTION | shift); return; }
        if (key == CB_MAC_LEFT) { set_special(held, CB_MAC_HOME, shift); return; }
        if (key == CB_MAC_RIGHT) { set_special(held, CB_MAC_END, shift); return; }
        if (key == CB_MAC_UP) { set_special(held, CB_MAC_HOME, CB_MOD_CONTROL | shift); return; }
        if (key == CB_MAC_DOWN) { set_special(held, CB_MAC_END, CB_MOD_CONTROL | shift); return; }
        if (!shift && key == CB_MAC_BACKSPACE) { set_macro(held, CB_MACRO_DELETE_LINE_START); return; }
        if (!shift && key == CB_MAC_FWD_DELETE) { set_macro(held, CB_MACRO_DELETE_LINE_END); return; }
    }
    /* 默认：Command→Ctrl；同时按住 Control 时为 Ctrl+Alt，按住 Option 时为 Ctrl+Win。 */
    unsigned forced = CB_MOD_CONTROL | shift;
    if (physical & CB_MOD_CONTROL) forced |= CB_MOD_OPTION;
    if (physical & CB_MOD_OPTION) forced |= CB_MOD_COMMAND;
    set_special(held, key, forced);
}

/* Option / Control 的 Mac 文字编辑与窗口习惯；返回 1 表示已处理。 */
static int option_control_rule(cb_held_key *held, uint16_t key, unsigned physical)
{
    unsigned shift = physical & CB_MOD_SHIFT;
    unsigned others = physical & ~CB_MOD_SHIFT;
    if (others == CB_MOD_OPTION) {
        if (is_arrow(key)) { set_special(held, key, CB_MOD_CONTROL | shift); return 1; }
        if (key == CB_MAC_BACKSPACE || key == CB_MAC_FWD_DELETE) {
            set_special(held, key, CB_MOD_CONTROL | shift);
            return 1;
        }
    }
    if (others == (CB_MOD_CONTROL | CB_MOD_OPTION) && is_arrow(key)) {
        /* ⌃⌥ + 方向键：Windows 窗口分屏（Win + 方向键）。 */
        set_special(held, key, CB_MOD_COMMAND | shift);
        return 1;
    }
    if (physical == CB_MOD_CONTROL) {
        if (key == CB_MAC_UP) { set_special(held, CB_MAC_TAB, CB_MOD_COMMAND); return 1; }
        if (key == CB_MAC_LEFT || key == CB_MAC_RIGHT) {
            set_special(held, key, CB_MOD_COMMAND | CB_MOD_CONTROL);
            return 1;
        }
    }
    return 0;
}

cb_key_result cb_key_process(cb_key_state *s, int type, uint16_t key, unsigned physical)
{
    unsigned previous = s->raw_mods;
    cb_key_result r = {key, 0, 0, 0, 0, 0, 0};
    if ((physical & CB_MOD_COMMAND) && !(previous & CB_MOD_COMMAND)) s->command_mode = CB_CMD_IDLE;
    if (!(physical & CB_MOD_COMMAND) && (previous & CB_MOD_COMMAND)) s->command_mode = CB_CMD_IDLE;
    if ((physical & CB_MOD_OPTION) && !(previous & CB_MOD_OPTION)) {
        s->option_used = 0;
        s->option_win = 0;
    }
    if (!(physical & CB_MOD_OPTION) && (previous & CB_MOD_OPTION)) {
        /* 单独按下并松开 Option 时发送一次 Win（打开开始菜单）。 */
        r.win_tap = !s->option_used && previous == CB_MOD_OPTION && physical == 0;
        s->option_win = 0;
    }
    s->raw_mods = physical;
    if (type == CB_KEY_FLAGS || key >= CB_KEY_COUNT) {
        r.before = r.after = cb_key_desired_mods(s);
        r.suppress = type == CB_KEY_FLAGS;
        return r;
    }
    cb_held_key *held = &s->held[key];
    int fresh = type == CB_KEY_DOWN && !held->down;
    if (fresh) {
        memset(held, 0, sizeof(*held));
        held->down = 1;
        held->output = key;
        if (physical & CB_MOD_OPTION) s->option_used = 1;
        if ((physical & CB_MOD_COMMAND) && key == CB_MAC_TAB) s->command_mode = CB_CMD_ALT;
        if (physical & CB_MOD_COMMAND) {
            if (s->command_mode == CB_CMD_ALT) {
                /* 窗口切换栏打开期间，方向键等都随 Alt 发送，用于在切换栏中选择。 */
            } else {
                s->command_mode = CB_CMD_USED;
                command_rule(s, held, key, physical);
                if (key == CB_MAC_V && held->suppress && !held->macro) r.paste_request = 1;
            }
        } else if (!option_control_rule(held, key, physical) && (physical & CB_MOD_OPTION)) {
            /* 其余 Option 组合按 Win 发送，例如 ⌥E 打开资源管理器。 */
            s->option_win = 1;
        }
    }
    if (held->down) {
        r.key = held->output;
        r.suppress = held->suppress;
        /* 删除类组合按住时持续重复；最小化只执行一次。 */
        if (type == CB_KEY_DOWN && held->macro &&
            (fresh || held->macro != CB_MACRO_MINIMIZE)) r.macro = held->macro;
    }
    r.before = cb_key_desired_mods(s);
    if (type == CB_KEY_UP) memset(held, 0, sizeof(*held));
    r.after = cb_key_desired_mods(s);
    return r;
}
