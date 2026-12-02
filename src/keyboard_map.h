#ifndef CB_KEYBOARD_MAP_H
#define CB_KEYBOARD_MAP_H
#include <stdint.h>
/* 纯 C 状态机使用平台无关的修饰键位，不依赖 CoreGraphics。
 * 输出修饰键位含义（交给 Moonlight 后）：CONTROL=Ctrl，OPTION=Alt，COMMAND=Win，SHIFT=Shift。 */
enum { CB_MOD_CONTROL = 1, CB_MOD_OPTION = 2, CB_MOD_COMMAND = 4, CB_MOD_SHIFT = 8 };
enum { CB_KEY_FLAGS, CB_KEY_DOWN, CB_KEY_UP };
/* macOS 虚拟键码，与当前键盘布局显示的字符无关。 */
enum {
    CB_MAC_A = 0, CB_MAC_S = 1, CB_MAC_H = 4, CB_MAC_F = 3, CB_MAC_Z = 6,
    CB_MAC_X = 7, CB_MAC_C = 8, CB_MAC_V = 9, CB_MAC_Q = 12, CB_MAC_W = 13,
    CB_MAC_E = 14, CB_MAC_R = 15, CB_MAC_Y = 16, CB_MAC_T = 17,
    CB_MAC_3 = 20, CB_MAC_4 = 21, CB_MAC_5 = 23,
    CB_MAC_N = 45, CB_MAC_M = 46, CB_MAC_TAB = 48, CB_MAC_SPACE = 49,
    CB_MAC_GRAVE = 50, CB_MAC_BACKSPACE = 51, CB_MAC_ESCAPE = 53,
    CB_MAC_INSERT = 114, CB_MAC_HOME = 115, CB_MAC_FWD_DELETE = 117,
    CB_MAC_F4 = 118, CB_MAC_END = 119,
    CB_MAC_LEFT = 123, CB_MAC_RIGHT = 124, CB_MAC_DOWN = 125, CB_MAC_UP = 126
};
/* 需要连续发送多个按键的组合，由平台层按顺序投递。 */
enum {
    CB_MACRO_NONE = 0,
    CB_MACRO_DELETE_LINE_START = 1, /* ⌘⌫：Shift+Home，再 Backspace */
    CB_MACRO_DELETE_LINE_END = 2,   /* ⌘⌦：Shift+End，再 Delete */
    CB_MACRO_MINIMIZE = 3           /* ⌘M / ⌘H：Alt+Space，再 N */
};
/* Command 在一次按住期间的用途：未决定 / 普通 Ctrl 组合 / ⌘Tab 窗口切换（Alt）。 */
enum { CB_CMD_IDLE = 0, CB_CMD_USED = 1, CB_CMD_ALT = 2 };
/*
 * 复制粘贴组合，取决于 Windows 前台程序：
 *   UNKNOWN（旧版 Windows / 尚未上报）：⌘C=Ctrl+Insert，⌘V=Shift+Insert，⌘X=Ctrl+X；
 *   TERMINAL：⌘C=Ctrl+Insert，⌘V=Shift+Insert，⌘X=Shift+Delete；
 *   STANDARD：⌘C=Ctrl+C，⌘V=Ctrl+V，⌘X=Ctrl+X。
 */
enum { CB_CLIP_UNKNOWN = 0, CB_CLIP_TERMINAL = 1, CB_CLIP_STANDARD = 2 };
#define CB_KEY_COUNT 128
typedef struct {
    unsigned char down, special, suppress, macro;
    uint16_t output;
    unsigned forced;
} cb_held_key;
typedef struct {
    cb_held_key held[CB_KEY_COUNT];
    unsigned raw_mods;
    int redo_shift_z;
    /* Command 不单独发送；Option 暂存，确认用于普通组合后才发送 Win。 */
    int command_mode;
    int option_used, option_win;
    /* 由平台层在每次处理按键前设置为当前 Windows 前台类别（CB_CLIP_*）。 */
    int clipboard_mode;
} cb_key_state;
typedef struct {
    uint16_t key;
    unsigned before, after;
    int suppress, paste_request, win_tap, macro;
} cb_key_result;
void cb_key_reset(cb_key_state *state, int redo_shift_z);
/* 静态对应：Control→Ctrl，Shift→Shift，Option→Win，Command→Ctrl。 */
unsigned cb_key_base_mods(unsigned physical_mods);
unsigned cb_key_desired_mods(const cb_key_state *state);
/* 同一键的抬起使用按下时保存的目标，不随修饰键松开顺序变化。 */
cb_key_result cb_key_process(cb_key_state *state, int type, uint16_t key, unsigned physical_mods);
#endif
