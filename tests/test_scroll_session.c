/* 真实主程序会话的网络模拟：平滑滚动能力协商、TCP 回退事件发送、UDP 确认及断线清理。
 * 不读取剪贴板，不向系统发送输入。 */
#include <assert.h>
#define main cb_application_main
#define cb_net_wait test_wait
#define cb_net_read test_read
#define cb_net_write test_write
#define cb_net_now test_now
#include "../src/main.c"
#undef main
#undef cb_net_wait
#undef cb_net_read
#undef cb_net_write
#undef cb_net_now

static int step, capability, writes, body_pending, ready_state, udp_active_state;
static cb_scroll_event sent_events[8];
static unsigned char test_caps_body[CB_SCROLL_CAPS_BODY_SIZE];

int test_wait(cb_socket s, int w, unsigned t)
{
    (void)s; (void)w; (void)t;
    ++step;
    if (step > 5) return -1;
    return (step == 2 && capability) ? 1 : 0;
}
uint64_t test_now(void) { return (uint64_t)step * 100; }

int test_read(cb_socket s, void *out, size_t n, unsigned t)
{
    (void)s; (void)t;
    if (n == CB_HEADER_SIZE) {
        cb_header h = {CB_SMOOTH_SCROLL_CAPS, 0, CB_SCROLL_CAPS_BODY_SIZE};
        cb_encode_header(out, &h);
        return 0;
    }
    assert(n == CB_SCROLL_CAPS_BODY_SIZE);
    memcpy(out, test_caps_body, CB_SCROLL_CAPS_BODY_SIZE);
    return 0;
}

int test_write(cb_socket s, const void *data, size_t n, unsigned t)
{
    (void)s; (void)t;
    if (!body_pending) {
        cb_header h;
        assert(n == CB_HEADER_SIZE && cb_decode_header(data, &h) == 0);
        assert(h.type == CB_SMOOTH_SCROLL_EVENT && h.sequence == 0 && h.length == CB_SCROLL_EVENT_BODY_SIZE);
        body_pending = 1;
    } else {
        assert(n == CB_SCROLL_EVENT_BODY_SIZE);
        assert(cb_scroll_decode_event(data, &sent_events[writes++]) == 0);
        body_pending = 0;
    }
    return 0;
}

int cb_platform_init(void) { return 0; }
void cb_platform_close(void) { }
void cb_platform_reset(void) { }
int cb_platform_poll(char **text, size_t *n) { *text = NULL; *n = 0; return 0; }
int cb_platform_set(const char *text, size_t n) { (void)text; (void)n; return 0; }
int cb_platform_random(unsigned char *out, size_t n) { memset(out, 0, n); return 0; }
int cb_platform_poll_content(cb_content *c) { memset(c, 0, sizeof(*c)); return 0; }
int cb_platform_set_content(const cb_content *c) { (void)c; return 0; }
void cb_platform_cleanup_cache(void) { }

int cb_keyboard_init(int m) { (void)m; return 0; }
void cb_keyboard_close(void) { }
void cb_keyboard_connected(int c) { (void)c; }
int cb_keyboard_caps_enabled(void) { return 0; }
void cb_keyboard_caps_ready(int ready) { (void)ready; }
unsigned cb_keyboard_caps_take(void) { return 0; }
int cb_keyboard_take_paste(void) { return 0; }
void cb_keyboard_finish_paste(int s) { (void)s; }
void cb_keyboard_scroll_ready(int ready) { ready_state = ready; }
void cb_keyboard_scroll_udp_set(int fd, const unsigned char token[CB_SCROLL_TOKEN_SIZE], int active) {
    (void)fd; (void)token; udp_active_state = active;
}
int cb_keyboard_wake_fd(void) { return -1; }
void cb_keyboard_wake_drain(void) { }
int cb_keyboard_foreground_enabled(void) {return 0;}
void cb_keyboard_set_windows_terminal(int kind) {(void)kind;}

static int emitted_index;
int cb_keyboard_scroll_take(cb_scroll_event *out)
{
    if (!ready_state || emitted_index >= 2) return 0;
    if (emitted_index == 0) {
        *out = (cb_scroll_event){cb_scroll_fp_from_pts(-12.0), cb_scroll_fp_from_pts(4.0),
                                 CB_SCROLL_PHASE_TOUCH_ACTIVE};
    } else {
        *out = (cb_scroll_event){0, 0, CB_SCROLL_PHASE_STOP};
    }
    ++emitted_index;
    return 1;
}

int main(void)
{
    const unsigned char token[CB_SCROLL_TOKEN_SIZE] = {1, 2, 3, 4, 5, 6, 7, 8};
    /* udp_port = 0 测试纯 TCP 回退链路。 */
    cb_scroll_encode_caps(test_caps_body, token, 0, CB_SCROLL_CAP_SMOOTH);

    /* 未收到能力协商时，绝不发送平滑滚动消息。 */
    capability = 0; step = writes = body_pending = emitted_index = ready_state = 0;
    run_session(1);
    assert(writes == 0 && ready_state == 0);

    /* 收到能力协商后，发送事件并在断开时复位就绪状态。 */
    capability = 1; step = writes = body_pending = emitted_index = ready_state = 0;
    run_session(1);
    assert(writes == 2);
    assert(sent_events[0].dy_fp == cb_scroll_fp_from_pts(-12.0));
    assert(sent_events[0].dx_fp == cb_scroll_fp_from_pts(4.0));
    assert(sent_events[0].phase == CB_SCROLL_PHASE_TOUCH_ACTIVE);
    assert(sent_events[1].phase == CB_SCROLL_PHASE_STOP);
    assert(ready_state == 0 && udp_active_state == 0);

    puts("Smooth scroll session negotiation, fallback and teardown tests passed");
    return 0;
}
