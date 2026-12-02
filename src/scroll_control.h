#ifndef CB_SCROLL_CONTROL_H
#define CB_SCROLL_CONTROL_H

#include "scroll_engine.h"
#include <stdint.h>

/*
 * Windows 120Hz 高精度平滑滚动引擎控制接口。
 * 全程只读取系统滚动行数用于归一化，绝不修改 Windows 系统设置。
 */
#ifdef _WIN32
int cb_scroll_guard_entry(int argc, char **argv); /* 保留兼容入口，始终返回 -1 */
int cb_scroll_init(void);
void cb_scroll_session_begin(
    const char *bind_ip,
    const char *port,
    const unsigned char token[CB_SCROLL_TOKEN_SIZE],
    uint16_t *out_udp_port
);
void cb_scroll_session_end(void);
void cb_scroll_push(const cb_scroll_event *ev);
int cb_scroll_take_udp_confirmed(void);
void cb_scroll_close(void);
int cb_scroll_close_wait(void);
#else
static inline int cb_scroll_guard_entry(int argc, char **argv) { (void)argc; (void)argv; return -1; }
static inline int cb_scroll_init(void) { return -1; }
static inline void cb_scroll_session_begin(
    const char *bind_ip,
    const char *port,
    const unsigned char token[CB_SCROLL_TOKEN_SIZE],
    uint16_t *out_udp_port
) {
    (void)bind_ip; (void)port; (void)token;
    if (out_udp_port) *out_udp_port = 0;
}
static inline void cb_scroll_session_end(void) { }
static inline void cb_scroll_push(const cb_scroll_event *ev) { (void)ev; }
static inline int cb_scroll_take_udp_confirmed(void) { return 0; }
static inline void cb_scroll_close(void) { }
static inline int cb_scroll_close_wait(void) { return 0; }
#endif

#endif /* CB_SCROLL_CONTROL_H */
