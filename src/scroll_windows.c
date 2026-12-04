/*
 * Windows 120Hz 高精度平滑滚动注入引擎。
 *
 * 架构要点：
 *   1. 单一高优先级后台线程同时负责 UDP 快车道收包与 120Hz 高精定时注入；
 *   2. 空闲时完全阻塞在内核事件上（0% CPU），收到滚动包瞬间唤醒并立即吐出首拍；
 *   3. 只读取 SPI_GETWHEELSCROLLLINES / SPI_GETWHEELSCROLLCHARS 归一化，
 *      从不改写 Windows 全局滚动设置，零广播卡顿、零退出恢复风险；
 *   4. 通过 SendInput(MOUSEEVENTF_WHEEL / HWHEEL) 以最小 ±1 粒度注入，
 *      同时支持垂直与水平双指滚动及触板急停。
 */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>

#include "net.h"
#include "scroll_control.h"
#include "scroll_engine.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

#ifndef SPI_GETWHEELSCROLLCHARS
#define SPI_GETWHEELSCROLLCHARS 0x006C
#endif

#ifndef MOUSEEVENTF_HWHEEL
#define MOUSEEVENTF_HWHEEL 0x01000
#endif

#define CB_SCROLL_TAG ((ULONG_PTR)0x43425332u)
/* 120Hz = 8.333ms（现代应用）；60Hz = 16.667ms（Java Swing）；30Hz = 33.333ms（Ctrl 缩放步进）。 */
#define CB_SCROLL_FRAME_120HZ_100NS (-83333LL)
#define CB_SCROLL_FRAME_60HZ_100NS  (-166667LL)
#define CB_SCROLL_FRAME_ZOOM_100NS  (-333333LL)
#define CB_SCROLL_ZOOM_STEP         120

static SRWLOCK scroll_lock = SRWLOCK_INIT;
static HANDLE worker_thread;
static HANDLE stop_event;
static HANDLE wake_event;
static WSAEVENT udp_event = WSA_INVALID_EVENT;
static HANDLE frame_timer;

static cb_scroll_engine engine;
static cb_socket udp_sock = CB_INVALID;
static unsigned char session_token[CB_SCROLL_TOKEN_SIZE];
static int session_active;
static uint32_t last_udp_seq;
static volatile LONG udp_confirmed_pending;
static int udp_confirmed_sent;

static unsigned cached_lines_v = 3u;
static unsigned cached_chars_h = 3u;
static ULONGLONG metrics_refreshed_ms;

static void refresh_system_metrics(ULONGLONG now_ms)
{
    if (metrics_refreshed_ms != 0 && now_ms >= metrics_refreshed_ms &&
        now_ms - metrics_refreshed_ms < 2000u) {
        return;
    }
    UINT lines = 3u;
    UINT chars = 3u;
    if (SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0) &&
        lines >= 1u && lines <= 100u) {
        cached_lines_v = (unsigned)lines;
    } else {
        cached_lines_v = 3u;
    }
    if (SystemParametersInfoW(SPI_GETWHEELSCROLLCHARS, 0, &chars, 0) &&
        chars >= 1u && chars <= 100u) {
        cached_chars_h = (unsigned)chars;
    } else {
        cached_chars_h = 3u;
    }
    metrics_refreshed_ms = now_ms;
}

static void inject_wheel(int delta_v, int delta_h)
{
    INPUT inputs[2];
    UINT count = 0;
    memset(inputs, 0, sizeof(inputs));
    if (delta_v != 0) {
        inputs[count].type = INPUT_MOUSE;
        inputs[count].mi.dwFlags = MOUSEEVENTF_WHEEL;
        inputs[count].mi.mouseData = (DWORD)(int32_t)delta_v;
        inputs[count].mi.dwExtraInfo = CB_SCROLL_TAG;
        ++count;
    }
    if (delta_h != 0) {
        inputs[count].type = INPUT_MOUSE;
        inputs[count].mi.dwFlags = MOUSEEVENTF_HWHEEL;
        inputs[count].mi.mouseData = (DWORD)(int32_t)delta_h;
        inputs[count].mi.dwExtraInfo = CB_SCROLL_TAG;
        ++count;
    }
    if (count > 0) {
        (void)SendInput(count, inputs, (int)sizeof(INPUT));
    }
}

/* 在持锁状态下排空全部已到达的 UDP 包；套接字非阻塞，单次调用微秒级完成。 */
static int drain_udp_locked(ULONGLONG now_ms)
{
    if (!session_active || udp_sock == CB_INVALID) {
        if (udp_event != WSA_INVALID_EVENT) {
            (void)WSAResetEvent(udp_event);
        }
        return 0;
    }
    WSANETWORKEVENTS net_events;
    (void)WSAEnumNetworkEvents(udp_sock, udp_event, &net_events);

    int got_motion = 0;
    unsigned char pkt[CB_SCROLL_UDP_SIZE];
    for (int limit = 0; limit < 128; ++limit) {
        int n = cb_net_udp_recv(udp_sock, pkt, sizeof(pkt));
        if (n <= 0) {
            break;
        }
        if (n != (int)CB_SCROLL_UDP_SIZE) {
            continue;
        }
        uint32_t seq = 0;
        cb_scroll_event ev;
        if (cb_scroll_decode_udp(pkt, session_token, &seq, &ev) != 0) {
            continue;
        }
        if (ev.phase == CB_SCROLL_PHASE_PROBE && seq == 0) {
            if (!udp_confirmed_sent) {
                udp_confirmed_sent = 1;
                InterlockedExchange(&udp_confirmed_pending, 1);
            }
            continue;
        }
        if (!cb_scroll_seq_accept(&last_udp_seq, seq)) {
            continue;
        }
        if (!udp_confirmed_sent) {
            udp_confirmed_sent = 1;
            InterlockedExchange(&udp_confirmed_pending, 1);
        }
        cb_scroll_engine_push(&engine, &ev, cached_lines_v, cached_chars_h, (uint64_t)now_ms);
        got_motion = 1;
    }
    return got_motion;
}

/*
 * 按鼠标下方窗口选择注入方式：
 *   SCROLL_MODE_SMOOTH：浏览器、VS Code 等现代应用，120Hz、±1 亚像素增量；
 *   SCROLL_MODE_JAVA：Java Swing / JetBrains IDE（SunAwt*），60Hz + 合并增量，避免冲刷单线程 EDT；
 *   SCROLL_MODE_LINE：资源管理器、文件对话框、桌面及老式 Win32 列表/树/文本控件，
 *     它们只按整行滚动，小于一行的滚轮量会被丢弃或攒成跳动，因此每次只输出整行的量。
 */
enum { SCROLL_MODE_SMOOTH = 0, SCROLL_MODE_JAVA = 1, SCROLL_MODE_LINE = 2 };

static int class_in(const WCHAR *cls, const WCHAR *const *list, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        if (wcscmp(cls, list[i]) == 0) return 1;
    return 0;
}

static int cursor_scroll_mode(void)
{
    static const WCHAR *const line_roots[] = {
        L"CabinetWClass", L"ExploreWClass", L"Progman", L"WorkerW", L"#32770",
        L"RegEdit_RegEdit", L"MMCMainFrame",
    };
    static const WCHAR *const line_controls[] = {
        L"DirectUIHWND", L"SHELLDLL_DefView", L"SysListView32", L"SysTreeView32",
        L"ListBox", L"ComboLBox", L"Edit", L"RichEdit20W", L"RICHEDIT50W",
    };
    POINT pt;
    if (!GetCursorPos(&pt)) return SCROLL_MODE_SMOOTH;
    HWND hwnd = WindowFromPoint(pt);
    if (hwnd == NULL) return SCROLL_MODE_SMOOTH;
    HWND root = GetAncestor(hwnd, GA_ROOT);
    WCHAR root_cls[64];
    WCHAR cls[64];
    memset(root_cls, 0, sizeof(root_cls));
    memset(cls, 0, sizeof(cls));
    (void)GetClassNameW(root ? root : hwnd, root_cls, 64);
    (void)GetClassNameW(hwnd, cls, 64);
    if (wcsncmp(root_cls, L"SunAwt", 6) == 0) return SCROLL_MODE_JAVA;
    if (class_in(root_cls, line_roots, sizeof(line_roots) / sizeof(line_roots[0])) ||
        class_in(cls, line_controls, sizeof(line_controls) / sizeof(line_controls[0])))
        return SCROLL_MODE_LINE;
    return SCROLL_MODE_SMOOTH;
}

static void arm_frame_timer(int mode, int ctrl_zoom)
{
    LARGE_INTEGER due;
    if (ctrl_zoom) {
        due.QuadPart = CB_SCROLL_FRAME_ZOOM_100NS;
    } else {
        due.QuadPart = mode == SCROLL_MODE_SMOOTH ? CB_SCROLL_FRAME_120HZ_100NS : CB_SCROLL_FRAME_60HZ_100NS;
    }
    (void)SetWaitableTimer(frame_timer, &due, 0, NULL, NULL, FALSE);
}

static int engine_has_work(int mode, int ctrl_zoom, int quantum_v, int quantum_h)
{
    if (ctrl_zoom) return cb_scroll_engine_zoom_active(&engine, CB_SCROLL_ZOOM_STEP);
    if (mode == SCROLL_MODE_LINE)
        return cb_scroll_engine_active_quantized(&engine, quantum_v < quantum_h ? quantum_v : quantum_h);
    return cb_scroll_engine_active_ex(&engine, mode == SCROLL_MODE_JAVA ? 8 : 1);
}

static DWORD WINAPI scroll_worker(void *unused)
{
    (void)unused;
    (void)SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    LARGE_INTEGER qpc_freq;
    LARGE_INTEGER prev_tick;
    QueryPerformanceFrequency(&qpc_freq);
    QueryPerformanceCounter(&prev_tick);
    int timer_armed = 0;
    int mode = SCROLL_MODE_SMOOTH;
    int prev_mode = SCROLL_MODE_SMOOTH;
    int prev_ctrl_zoom = 0;
    ULONGLONG class_checked_ms = 0;

    HANDLE idle_handles[3] = { stop_event, wake_event, (HANDLE)udp_event };
    HANDLE active_handles[4] = { stop_event, wake_event, (HANDLE)udp_event, frame_timer };

    for (;;) {
        DWORD wait = WaitForMultipleObjects(
            timer_armed ? 4u : 3u,
            timer_armed ? active_handles : idle_handles,
            FALSE,
            INFINITE
        );
        if (wait == WAIT_OBJECT_0 || wait == WAIT_FAILED) {
            break;
        }

        ULONGLONG now_ms = GetTickCount64();
        refresh_system_metrics(now_ms);
        if (!timer_armed || class_checked_ms == 0 ||
            (now_ms >= class_checked_ms && now_ms - class_checked_ms >= 100u)) {
            mode = cursor_scroll_mode();
            class_checked_ms = now_ms;
        }

        int ctrl_zoom = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        int quantum_v = cb_scroll_line_quantum(cached_lines_v);
        int quantum_h = cb_scroll_line_quantum(cached_chars_h);
        double default_dt = ctrl_zoom ? 33.333 : (mode == SCROLL_MODE_SMOOTH ? 8.333 : 16.667);
        double min_interval = ctrl_zoom ? 30.0 : (mode == SCROLL_MODE_SMOOTH ? 7.5 : 15.0);

        LARGE_INTEGER now_qpc;
        QueryPerformanceCounter(&now_qpc);
        double elapsed_ms = default_dt;
        if (timer_armed && qpc_freq.QuadPart > 0) {
            elapsed_ms = (double)(now_qpc.QuadPart - prev_tick.QuadPart) * 1000.0 / (double)qpc_freq.QuadPart;
        }
        double dt_ms = elapsed_ms;
        if (dt_ms < 1.0) dt_ms = 1.0;
        if (dt_ms > 50.0) dt_ms = 50.0;

        int emit_v = 0;
        int emit_h = 0;
        int timer_fired = (wait == WAIT_OBJECT_0 + 3) || (timer_armed && elapsed_ms >= min_interval);
        int should_step = timer_fired;
        int active_after = 0;

        AcquireSRWLockExclusive(&scroll_lock);
        if (ctrl_zoom != prev_ctrl_zoom || mode != prev_mode) {
            /* 切换缩放 / 窗口类型时清空旧余量，防止残留位移串扰到另一个窗口。 */
            if (ctrl_zoom != prev_ctrl_zoom) cb_scroll_engine_stop(&engine);
            else { engine.remainder_y = 0.0; engine.remainder_x = 0.0; }
            prev_ctrl_zoom = ctrl_zoom;
            prev_mode = mode;
        }
        if (wait == WAIT_OBJECT_0 + 2) {
            if (drain_udp_locked(now_ms) && !timer_armed) {
                /* 从空闲状态收到首包时立即执行首拍，不额外等待。 */
                should_step = 1;
                dt_ms = default_dt;
            }
        } else if (wait == WAIT_OBJECT_0 + 1) {
            /* TCP 回退推入或会话变更唤醒。 */
            if (!timer_armed && engine_has_work(mode, ctrl_zoom, quantum_v, quantum_h)) {
                should_step = 1;
                dt_ms = default_dt;
            }
        }
        if (should_step) {
            if (ctrl_zoom) {
                emit_v = cb_scroll_engine_step_zoom(&engine, CB_SCROLL_ZOOM_STEP);
                emit_h = 0;
            } else if (mode == SCROLL_MODE_LINE) {
                cb_scroll_engine_step_quantized(&engine, dt_ms, (uint64_t)now_ms,
                    quantum_v, quantum_h, &emit_v, &emit_h);
            } else if (mode == SCROLL_MODE_JAVA) {
                cb_scroll_engine_step_ex(&engine, dt_ms, (uint64_t)now_ms, 20.0, 28.0, 8, &emit_v, &emit_h);
            } else {
                cb_scroll_engine_step(&engine, dt_ms, (uint64_t)now_ms, &emit_v, &emit_h);
            }
            prev_tick = now_qpc;
        }
        active_after = engine_has_work(mode, ctrl_zoom, quantum_v, quantum_h);
        ReleaseSRWLockExclusive(&scroll_lock);

        if (emit_v != 0 || emit_h != 0) {
            inject_wheel(emit_v, emit_h);
        }

        if (active_after) {
            if (!timer_armed || should_step) {
                arm_frame_timer(mode, ctrl_zoom);
                timer_armed = 1;
            }
        } else if (timer_armed) {
            (void)CancelWaitableTimer(frame_timer);
            timer_armed = 0;
        }
    }

    (void)CancelWaitableTimer(frame_timer);
    return 0;
}

int cb_scroll_guard_entry(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    return -1;
}

int cb_scroll_init(void)
{
    if (worker_thread != NULL) {
        return 0;
    }
    cb_scroll_engine_init(&engine, 1.0);
    refresh_system_metrics(GetTickCount64());

    stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    wake_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    udp_event = WSACreateEvent();
    frame_timer = CreateWaitableTimerExW(
        NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS
    );
    if (frame_timer == NULL) {
        frame_timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    }
    if (stop_event == NULL || wake_event == NULL ||
        udp_event == WSA_INVALID_EVENT || frame_timer == NULL) {
        cb_scroll_close();
        return -1;
    }

    worker_thread = CreateThread(NULL, 0, scroll_worker, NULL, 0, NULL);
    if (worker_thread == NULL) {
        cb_scroll_close();
        return -1;
    }

    printf("Windows 120Hz smooth scroll engine ready (calibrated to %u lines / %u chars; system settings untouched).\n",
           cached_lines_v, cached_chars_h);
    return 0;
}

void cb_scroll_session_begin(
    const char *bind_ip,
    const char *port,
    const unsigned char token[CB_SCROLL_TOKEN_SIZE],
    uint16_t *out_udp_port
)
{
    uint16_t bound = 0;
    cb_socket sock = CB_INVALID;
    if (out_udp_port != NULL) {
        *out_udp_port = 0;
    }
    if (worker_thread == NULL || token == NULL) {
        return;
    }
    if (bind_ip != NULL && port != NULL) {
        sock = cb_net_udp_bind(bind_ip, port, &bound);
        if (sock != CB_INVALID &&
            WSAEventSelect(sock, udp_event, FD_READ) != 0) {
            cb_net_close(sock);
            sock = CB_INVALID;
            bound = 0;
        }
    }

    AcquireSRWLockExclusive(&scroll_lock);
    if (udp_sock != CB_INVALID) {
        (void)WSAEventSelect(udp_sock, NULL, 0);
        cb_net_close(udp_sock);
    }
    udp_sock = sock;
    memcpy(session_token, token, CB_SCROLL_TOKEN_SIZE);
    session_active = 1;
    last_udp_seq = 0;
    udp_confirmed_sent = 0;
    InterlockedExchange(&udp_confirmed_pending, 0);
    cb_scroll_engine_stop(&engine);
    ReleaseSRWLockExclusive(&scroll_lock);

    if (out_udp_port != NULL) {
        *out_udp_port = bound;
    }
    if (wake_event != NULL) {
        SetEvent(wake_event);
    }
}

void cb_scroll_session_end(void)
{
    if (worker_thread == NULL) {
        return;
    }
    AcquireSRWLockExclusive(&scroll_lock);
    session_active = 0;
    memset(session_token, 0, sizeof(session_token));
    last_udp_seq = 0;
    udp_confirmed_sent = 0;
    InterlockedExchange(&udp_confirmed_pending, 0);
    cb_scroll_engine_stop(&engine);
    if (udp_sock != CB_INVALID) {
        (void)WSAEventSelect(udp_sock, NULL, 0);
        cb_net_close(udp_sock);
        udp_sock = CB_INVALID;
    }
    if (udp_event != WSA_INVALID_EVENT) {
        (void)WSAResetEvent(udp_event);
    }
    ReleaseSRWLockExclusive(&scroll_lock);

    if (wake_event != NULL) {
        SetEvent(wake_event);
    }
}

void cb_scroll_push(const cb_scroll_event *ev)
{
    if (worker_thread == NULL || ev == NULL) {
        return;
    }
    ULONGLONG now_ms = GetTickCount64();
    AcquireSRWLockExclusive(&scroll_lock);
    if (session_active) {
        cb_scroll_engine_push(&engine, ev, cached_lines_v, cached_chars_h, (uint64_t)now_ms);
    }
    ReleaseSRWLockExclusive(&scroll_lock);
    SetEvent(wake_event);
}

int cb_scroll_take_udp_confirmed(void)
{
    return InterlockedExchange(&udp_confirmed_pending, 0) != 0;
}

static int finish_scroll(DWORD timeout)
{
    cb_scroll_session_end();
    if (stop_event != NULL) {
        SetEvent(stop_event);
    }
    if (worker_thread != NULL) {
        (void)WaitForSingleObject(worker_thread, timeout);
        CloseHandle(worker_thread);
        worker_thread = NULL;
    }
    if (frame_timer != NULL) {
        CloseHandle(frame_timer);
        frame_timer = NULL;
    }
    if (udp_event != WSA_INVALID_EVENT) {
        WSACloseEvent(udp_event);
        udp_event = WSA_INVALID_EVENT;
    }
    if (wake_event != NULL) {
        CloseHandle(wake_event);
        wake_event = NULL;
    }
    if (stop_event != NULL) {
        CloseHandle(stop_event);
        stop_event = NULL;
    }
    return 0;
}

void cb_scroll_close(void)
{
    (void)finish_scroll(3000);
}

int cb_scroll_close_wait(void)
{
    return finish_scroll(INFINITE);
}
