#ifndef CB_KEYBOARD_H
#define CB_KEYBOARD_H
#include <stddef.h>
#include "scroll_engine.h"
#ifdef __APPLE__
/* 可选功能：不启用时，不安装事件监听、不要求额外系统权限。 */
int cb_keyboard_init(int redo_shift_z);
void cb_keyboard_close(void);
void cb_keyboard_connected(int connected);
int cb_keyboard_caps_enabled(void);
void cb_keyboard_caps_ready(int ready);
unsigned cb_keyboard_caps_take(void);
/* 主线程取得粘贴请求；只返回请求，不读取或重发 Mac 剪贴板旧内容。 */
int cb_keyboard_take_paste(void);
/* 通知键盘模块 Windows 端是否支持新平滑滚动引擎。 */
void cb_keyboard_scroll_ready(int ready);
/* 配置或停用 Mac->Windows 平滑滚动 UDP 快车道（-1 表示停用）。 */
void cb_keyboard_scroll_udp_set(int fd, const unsigned char token[CB_SCROLL_TOKEN_SIZE], int active);
/* 从 TCP 回退队列取出一条平滑滚动事件；有事件返回 1，无事件返回 0。 */
int cb_keyboard_scroll_take(cb_scroll_event *out);
/* 返回主循环即时唤醒管道读端（未初始化时返回 -1），消除 100ms 轮询延迟。 */
int cb_keyboard_wake_fd(void);
void cb_keyboard_wake_drain(void);
/* 等所有待发送文字均已确认后才执行；无待同步文字时直接使用 Windows 剪贴板。 */
void cb_keyboard_finish_paste(int success);
/* 键盘映射已启用时返回 1，此时请求 Windows 上报前台程序类别。 */
int cb_keyboard_foreground_enabled(void);
/* Windows 前台：1=终端类，0=其它，-1=未知（旧版 Windows 或尚未上报，按终端处理）。 */
void cb_keyboard_set_windows_terminal(int kind);
#else
/* Windows 沿用 Moonlight 的键盘输入，不需要新增注入模块。 */
static inline int cb_keyboard_init(int redo_shift_z) { (void)redo_shift_z; return -1; }
static inline void cb_keyboard_close(void) { }
static inline void cb_keyboard_connected(int connected) { (void)connected; }
static inline int cb_keyboard_caps_enabled(void) { return 0; }
static inline void cb_keyboard_caps_ready(int ready) { (void)ready; }
static inline unsigned cb_keyboard_caps_take(void) { return 0; }
static inline int cb_keyboard_take_paste(void) { return 0; }
static inline void cb_keyboard_scroll_ready(int ready) { (void)ready; }
static inline void cb_keyboard_scroll_udp_set(int fd, const unsigned char token[CB_SCROLL_TOKEN_SIZE], int active) {
    (void)fd; (void)token; (void)active;
}
static inline int cb_keyboard_scroll_take(cb_scroll_event *out) { (void)out; return 0; }
static inline int cb_keyboard_wake_fd(void) { return -1; }
static inline void cb_keyboard_wake_drain(void) { }
static inline void cb_keyboard_finish_paste(int success) { (void)success; }
static inline int cb_keyboard_foreground_enabled(void) { return 0; }
static inline void cb_keyboard_set_windows_terminal(int kind) { (void)kind; }
#endif
#endif