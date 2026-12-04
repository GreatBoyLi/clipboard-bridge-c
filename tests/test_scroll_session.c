/* 真实主程序会话的网络模拟：能力协商、行数下发、200ms 活跃续租、立即释放 0 及旧帧兼容。
 * 不读取剪贴板，不修改 Windows 系统设置。 */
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

static int step, mode, writes, body_pending;
static unsigned char sent_lines[8];

/* mode: 0=无能力协商，1=收到 CB_SCROLL_CAPS，2=收到旧版 CB_SMOOTH_SCROLL_CAPS 应静默忽略 */
int test_wait(cb_socket s, int w, unsigned t)
{
    (void)s; (void)w; (void)t;
    ++step;
    if (step > 6) return -1;
    return (step == 2 && mode != 0) ? 1 : 0;
}
uint64_t test_now(void) { return (uint64_t)step * 100; }

int test_read(cb_socket s, void *out, size_t n, unsigned t)
{
    (void)s; (void)t;
    if (mode == 1) {
        assert(n == CB_HEADER_SIZE);
        cb_header h = {CB_SCROLL_CAPS, 0, 0};
        cb_encode_header(out, &h);
        return 0;
    }
    if (n == CB_HEADER_SIZE) {
        cb_header h = {CB_SMOOTH_SCROLL_CAPS, 0, 12};
        cb_encode_header(out, &h);
        return 0;
    }
    assert(n == 12);
    memset(out, 0, n);
    return 0;
}

int test_write(cb_socket s, const void *data, size_t n, unsigned t)
{
    (void)s; (void)t;
    if (!body_pending) {
        cb_header h;
        assert(n == CB_HEADER_SIZE && cb_decode_header(data, &h) == 0);
        assert(h.type == CB_SCROLL_LINES && h.sequence == 0 && h.length == 1);
        body_pending = 1;
    } else {
        assert(n == 1 && writes < 8);
        sent_lines[writes++] = *(const unsigned char *)data;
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
unsigned cb_keyboard_scroll_lines(void) { return step <= 4 ? 3u : 0u; }
int cb_keyboard_wake_fd(void) { return -1; }
void cb_keyboard_wake_drain(void) { }
int cb_keyboard_foreground_enabled(void) { return 0; }
void cb_keyboard_set_windows_terminal(int kind) { (void)kind; }

int main(void)
{
    /* 未收到能力协商时，绝不发送滚动行数消息。 */
    mode = 0; step = writes = body_pending = 0;
    run_session(1);
    assert(writes == 0);

    /* 收到 CB_SCROLL_CAPS 后：首次下发 3，200ms 续租一次 3，回落为 0 时立即释放且不重复发送。 */
    mode = 1; step = writes = body_pending = 0;
    run_session(1);
    assert(writes == 3);
    assert(sent_lines[0] == 3 && sent_lines[1] == 3 && sent_lines[2] == 0);

    /* 收到未升级对端的 CB_SMOOTH_SCROLL_CAPS 时不断开、也不误发滚动行数。 */
    mode = 2; step = writes = body_pending = 0;
    run_session(1);
    assert(writes == 0 && step == 7);

    puts("Scroll line session negotiation, renewal and release tests passed");
    return 0;
}
