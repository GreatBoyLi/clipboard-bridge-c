#ifndef CB_SCROLL_CONTROL_H
#define CB_SCROLL_CONTROL_H
/*
 * Windows 滚动行数控制：Mac 按两指滑动速度请求 1~5 行，
 * 独立守护进程临时修改「每次滚动行数」，退出、断线、超时都会恢复原值。
 * 滚动事件本身仍由 Moonlight 原样转发。
 */
#ifdef _WIN32
int cb_scroll_guard_entry(int argc, char **argv); /* -1：普通启动；否则为守护进程退出码 */
int cb_scroll_init(void);
int cb_scroll_set(unsigned lines); /* 0 恢复原值，1~5 临时行数 */
void cb_scroll_close(void);
/* 桌面切换必须等守护进程恢复完成；失败时阻止下一台设备自动启动。 */
int cb_scroll_close_wait(void);
#else
static inline int cb_scroll_guard_entry(int argc, char **argv) { (void)argc; (void)argv; return -1; }
static inline int cb_scroll_init(void) { return -1; }
static inline int cb_scroll_set(unsigned lines) { (void)lines; return -1; }
static inline void cb_scroll_close(void) { }
static inline int cb_scroll_close_wait(void) { return 0; }
#endif
#endif
