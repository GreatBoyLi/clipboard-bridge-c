#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#include "keyboard.h"
#include "keyboard_map.h"
#include "protocol.h"
#include "scroll_engine.h"
#include "multitouch.h"
#include "caps_hold.h"
#include "caps_hid.h"
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

/* 所有映射状态只由事件线程访问；主线程只通过互斥锁传递连接/粘贴/滚动状态。 */
static pthread_t worker;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t udp_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t started = PTHREAD_COND_INITIALIZER;
static int running, startup_status, connected, redo_mode, stopping;
/* 0=无请求，1=等待取快照，2=等待文字队列清空，3=可执行，4=取消。 */
static int paste_phase;
static pid_t paste_pid;
/* 主线程/底层触点线程交接 swipe 请求，实际按键由事件线程即时唤醒发送。 */
static int three_finger_enabled, smooth_scroll_enabled, smooth_peer_ready;
static double scroll_scale = 1.0;
static int scroll_invert;
static int scroll_in_flight;
static unsigned short navigation_key;
static pid_t navigation_pid;
static CFAbsoluteTime navigation_time;
static CFRunLoopRef worker_loop;
static CFRunLoopSourceRef nav_source;
static CFMachPortRef tap;
static CGEventSourceRef event_source;
static cb_key_state state;
static unsigned forwarded_mods;
static int context_active, wait_neutral;
/* 1=Command+Tab 切换 Windows 窗口（Alt+Tab）；0=直接切回上一个 Mac 应用。 */
static int cmd_tab_windows = 1;
static int mac_cmd_tab_active;
static pid_t previous_mac_pid;
static int caps_enabled, caps_peer_ready;
static cb_caps_hold caps_hold;
typedef struct { unsigned action; pid_t pid; uint64_t time; } caps_request;
static caps_request caps_queue[8];
static unsigned caps_head, caps_count;
static pid_t target_pid;
/* TCP 回退平滑滚动队列（有界，连续同相增量合并）与主循环唤醒管道。 */
#define CB_SCROLL_QUEUE_CAP 64u
static cb_scroll_event scroll_queue[CB_SCROLL_QUEUE_CAP];
static unsigned scroll_head, scroll_count;
static int wake_pipe[2] = {-1, -1};
/* UDP 平滑滚动快车道（独立轻量锁，回调内仅执行非阻塞 send）。 */
static int scroll_udp_fd = -1;
static int scroll_udp_active;
static unsigned char scroll_udp_token[CB_SCROLL_TOKEN_SIZE];
static uint32_t scroll_udp_seq;
/* 可选诊断只报告前台状态、修饰键和专用组合键，不记录正文或普通输入。 */
static int debug_enabled;
static unsigned debug_events;
static pid_t debug_front_pid = -1;
static int debug_connection = -1;

static void wake_main_loop(void)
{
    int fd = wake_pipe[1];
    if (fd >= 0) {
        unsigned char byte = 1;
        ssize_t ignored = write(fd, &byte, 1);
        (void)ignored;
    }
}

static unsigned physical_mods(CGEventFlags flags)
{
    unsigned result = 0;
    if (flags & kCGEventFlagMaskControl) result |= CB_MOD_CONTROL;
    if (flags & kCGEventFlagMaskAlternate) result |= CB_MOD_OPTION;
    if (flags & kCGEventFlagMaskCommand) result |= CB_MOD_COMMAND;
    if (flags & kCGEventFlagMaskShift) result |= CB_MOD_SHIFT;
    return result;
}
static CGEventFlags mapped_flags(unsigned mods)
{
    CGEventFlags flags = 0;
    if (mods & CB_MOD_CONTROL) flags |= kCGEventFlagMaskControl;
    if (mods & CB_MOD_OPTION) flags |= kCGEventFlagMaskAlternate;
    if (mods & CB_MOD_COMMAND) flags |= kCGEventFlagMaskCommand;
    if (mods & CB_MOD_SHIFT) flags |= kCGEventFlagMaskShift;
    return flags;
}

/* 标记本程序向 Moonlight 进程定向投递的合成事件，防止被自身 tap 二次改写。 */
#define CB_SYNTHETIC_KEY_TAG ((int64_t)0x43424b45LL)

/* 定向投递给目标 Moonlight 进程，绕开 macOS 全局热键表，
 * 避免 Option->Command 转换后误触发本机 Command+E / Spotlight 等全局快捷键。 */
static void post_event(CGEventTapProxy proxy, CGEventRef event)
{
    (void)proxy;
    if (target_pid <= 0) return;
    CGEventSetIntegerValueField(event, kCGEventSourceUserData, CB_SYNTHETIC_KEY_TAG);
    CGEventPostToPid(target_pid, event);
}
static void post_key(CGEventTapProxy proxy, unsigned short key, int down, unsigned mods)
{
    CGEventRef event = CGEventCreateKeyboardEvent(event_source, key, down);
    if (!event) return;
    CGEventSetFlags(event, mapped_flags(mods));
    post_event(proxy, event);
    CFRelease(event);
}

/* 先释放多余修饰键，再按下需要的键，避免生成 Alt+Ctrl+Insert 等错误组合。 */
static void sync_mods(CGEventTapProxy proxy, unsigned wanted, CGEventFlags extras)
{
    static const unsigned bits[] = {CB_MOD_CONTROL, CB_MOD_OPTION, CB_MOD_COMMAND, CB_MOD_SHIFT};
    static const CGKeyCode codes[] = {59, 58, 55, 56};
    for (int press = 0; press < 2; ++press) {
        for (unsigned i = 0; i < 4; ++i) {
            int has = (forwarded_mods & bits[i]) != 0;
            int needs = (wanted & bits[i]) != 0;
            if (has == needs || needs != press) continue;
            CGEventRef event = CGEventCreateKeyboardEvent(event_source, codes[i], needs);
            if (!event) continue;
            if (needs) forwarded_mods |= bits[i];
            else forwarded_mods &= ~bits[i];
            CGEventSetType(event, kCGEventFlagsChanged);
            CGEventSetFlags(event, mapped_flags(forwarded_mods) | extras);
            post_event(proxy, event);
            CFRelease(event);
        }
    }
}

static int32_t clamp_fp_sum(int32_t a, int32_t b)
{
    long long s = (long long)a + (long long)b;
    if (s > CB_SCROLL_MAX_FP) return CB_SCROLL_MAX_FP;
    if (s < -CB_SCROLL_MAX_FP) return -CB_SCROLL_MAX_FP;
    return (int32_t)s;
}

static void enqueue_scroll_tcp(cb_scroll_event ev)
{
    int notify = 0;
    pthread_mutex_lock(&mutex);
    if (connected && smooth_peer_ready && smooth_scroll_enabled) {
        int pure_motion = (ev.phase == CB_SCROLL_PHASE_TOUCH_ACTIVE ||
                           ev.phase == CB_SCROLL_PHASE_MOMENTUM ||
                           ev.phase == 0);
        if (ev.phase & (CB_SCROLL_PHASE_STOP | CB_SCROLL_PHASE_TOUCH_BEGIN)) {
            /* 停止或新触摸立即生效，清空陈旧排队的旧增量。 */
            scroll_head = 0;
            scroll_count = 0;
        }
        if (scroll_count > 0 && pure_motion) {
            unsigned last_idx = (scroll_head + scroll_count - 1u) % CB_SCROLL_QUEUE_CAP;
            if (scroll_queue[last_idx].phase == ev.phase) {
                scroll_queue[last_idx].dy_fp = clamp_fp_sum(scroll_queue[last_idx].dy_fp, ev.dy_fp);
                scroll_queue[last_idx].dx_fp = clamp_fp_sum(scroll_queue[last_idx].dx_fp, ev.dx_fp);
                notify = 1;
                pthread_mutex_unlock(&mutex);
                wake_main_loop();
                return;
            }
        }
        if (scroll_count == CB_SCROLL_QUEUE_CAP) {
            /* 队列满时丢弃最旧条目，优先保留最新滚动状态。 */
            scroll_head = (scroll_head + 1u) % CB_SCROLL_QUEUE_CAP;
            scroll_count--;
        }
        unsigned tail = (scroll_head + scroll_count) % CB_SCROLL_QUEUE_CAP;
        scroll_queue[tail] = ev;
        scroll_count++;
        notify = 1;
    }
    pthread_mutex_unlock(&mutex);
    if (notify) wake_main_loop();
}

static void dispatch_scroll_event(cb_scroll_event ev, int force_tcp)
{
    if (!force_tcp) {
        int sent_udp = 0;
        pthread_mutex_lock(&udp_mutex);
        if (scroll_udp_active && scroll_udp_fd >= 0) {
            unsigned char pkt[CB_SCROLL_UDP_SIZE];
            if (++scroll_udp_seq == 0) scroll_udp_seq = 1;
            cb_scroll_encode_udp(pkt, scroll_udp_token, scroll_udp_seq, &ev);
            ssize_t n = send(scroll_udp_fd, pkt, sizeof(pkt), 0);
            if (n == (ssize_t)sizeof(pkt)) sent_udp = 1;
        }
        pthread_mutex_unlock(&udp_mutex);
        if (sent_udp) return;
    }
    enqueue_scroll_tcp(ev);
}

/* 离开 Moonlight、断线或退出时，只向原进程释放已转换的按键并停止残留滚动。 */
static void release_state(void)
{
    if (target_pid > 0) {
        for (unsigned i = 0; i < CB_KEY_COUNT; ++i) {
            cb_held_key *held = &state.held[i];
            if (held->down && !held->suppress)
                post_key(NULL, held->output, 0, forwarded_mods);
        }
        sync_mods(NULL, 0, 0);
    }
    if (scroll_in_flight) {
        scroll_in_flight = 0;
        dispatch_scroll_event((cb_scroll_event){0, 0, CB_SCROLL_PHASE_STOP}, 1);
    }
    cb_key_reset(&state, redo_mode);
    cb_caps_cancel(&caps_hold);
    forwarded_mods = 0;
    mac_cmd_tab_active = 0;
    pthread_mutex_lock(&mutex);
    paste_phase = 0;
    paste_pid = 0;
    navigation_key = 0;
    caps_head = caps_count = 0;
    pthread_mutex_unlock(&mutex);
}

/* 两个线程各自直接查询前台进程，不能跨线程读取映射状态。 */
static pid_t foreground_moonlight(void)
{
    @autoreleasepool {
        pid_t focused_pid = 0;
        ProcessSerialNumber psn = {0, 0};
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        OSStatus focus_error = GetFrontProcess(&psn);
        if (focus_error == noErr) focus_error = GetProcessPID(&psn, &focused_pid);
#pragma clang diagnostic pop
        if (focus_error != noErr || focused_pid <= 0) return 0;
        NSRunningApplication *app = focused_pid > 0 ?
            [NSRunningApplication runningApplicationWithProcessIdentifier:focused_pid] : nil;
        return [[app bundleIdentifier] isEqualToString:@"com.moonlight-stream.Moonlight"] ? focused_pid : 0;
    }
}

/* 底层触点回调只读系统上下文，不访问事件线程独占的映射状态。 */
static pid_t touch_context(void)
{
    pthread_mutex_lock(&mutex);
    int ready = connected;
    pthread_mutex_unlock(&mutex);
    if (!ready || physical_mods(CGEventSourceFlagsState(kCGEventSourceStateHIDSystemState))) return 0;
    return foreground_moonlight();
}
static void queue_touch_navigation(unsigned short key, pid_t pid)
{
    CFRunLoopRef loop = NULL;
    CFRunLoopSourceRef source = NULL;
    pthread_mutex_lock(&mutex);
    if (three_finger_enabled && connected && !navigation_key) {
        navigation_key = key;
        navigation_pid = pid;
        navigation_time = CFAbsoluteTimeGetCurrent();
        loop = worker_loop;
        source = nav_source;
    }
    pthread_mutex_unlock(&mutex);
    if (loop && source) {
        CFRunLoopSourceSignal(source);
        CFRunLoopWakeUp(loop);
    }
}

#ifndef cb_activate_mac_app
#ifdef NSRunningApplication
static void cb_activate_mac_app(pid_t moonlight_pid, int reverse, pid_t preferred_pid)
{
    (void)moonlight_pid;
    (void)reverse;
    (void)preferred_pid;
}
#else
static int try_activate_mac_pid(pid_t pid, pid_t exclude_pid)
{
    if (pid <= 0 || pid == exclude_pid) return 0;
    NSRunningApplication *target = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
    if (!target || target.terminated || target.activationPolicy != NSApplicationActivationPolicyRegular)
        return 0;
    if ([target.bundleIdentifier isEqualToString:@"com.moonlight-stream.Moonlight"])
        return 0;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    return [target activateWithOptions:NSApplicationActivateIgnoringOtherApps] ? 1 : 0;
#pragma clang diagnostic pop
}

static void post_system_key(CGKeyCode key, int down, CGEventFlags flags, int is_flags_changed)
{
    CGEventRef ev = CGEventCreateKeyboardEvent(NULL, key, down != 0);
    if (!ev) return;
    if (is_flags_changed) CGEventSetType(ev, kCGEventFlagsChanged);
    CGEventSetFlags(ev, flags);
    CGEventSetIntegerValueField(ev, kCGEventSourceUserData, CB_SYNTHETIC_KEY_TAG);
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
}

/*
 * Moonlight 开启「捕获系统快捷键」时会锁定 Command+Tab（这是 Option->Win 转发必需的）。
 * 切回 Mac 模式时：先将焦点让给无窗口的 Clipboard Bridge 菜单栏应用，使 Moonlight
 * 立刻释放快捷键锁而不切走画面，再补发 Command+Tab 唤起 macOS 原生应用切换栏；
 * 若处于纯 CLI 模式无法让出焦点，则回退为直接激活上一个 Mac 应用。
 */
static void cb_activate_mac_app(pid_t moonlight_pid, int reverse, pid_t preferred_pid)
{
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        @autoreleasepool {
            int yielded = 0;
            NSArray<NSRunningApplication *> *helpers =
                [NSRunningApplication runningApplicationsWithBundleIdentifier:@"net.greatboyli.clipboardbridge"];
            if (helpers.count > 0) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
                [helpers.firstObject activateWithOptions:NSApplicationActivateIgnoringOtherApps];
#pragma clang diagnostic pop
                for (int i = 0; i < 16; ++i) {
                    if (foreground_moonlight() == 0) {
                        yielded = 1;
                        break;
                    }
                    usleep(5000);
                }
            }
            if (yielded) {
                /* 留出约 15ms 给 Moonlight 完成 resignActive 并解除快捷键捕获。 */
                usleep(15000);
                CGEventFlags tab_flags = kCGEventFlagMaskCommand |
                    (reverse ? kCGEventFlagMaskShift : 0);
                int cmd_still_down = (CGEventSourceFlagsState(kCGEventSourceStateHIDSystemState) &
                    kCGEventFlagMaskCommand) != 0;
                post_system_key(55, 1, tab_flags, 1);
                post_system_key(CB_MAC_TAB, 1, tab_flags, 0);
                post_system_key(CB_MAC_TAB, 0, tab_flags, 0);
                if (!cmd_still_down) {
                    /* 极快轻点在让出焦点期间已松开 Command：补发松开避免切换栏滞留屏幕。 */
                    usleep(10000);
                    post_system_key(55, 0, 0, 1);
                }
                return;
            }
            if (try_activate_mac_pid(preferred_pid, moonlight_pid)) return;
            CFArrayRef windows = CGWindowListCopyWindowInfo(
                kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
                kCGNullWindowID);
            if (windows) {
                CFIndex count = CFArrayGetCount(windows);
                int switched = 0;
                for (CFIndex i = 0; i < count && !switched; ++i) {
                    CFDictionaryRef info = (CFDictionaryRef)CFArrayGetValueAtIndex(windows, i);
                    CFNumberRef layer_num = info ? CFDictionaryGetValue(info, kCGWindowLayer) : NULL;
                    CFNumberRef pid_num = info ? CFDictionaryGetValue(info, kCGWindowOwnerPID) : NULL;
                    int layer = -1;
                    pid_t owner = 0;
                    if (layer_num && pid_num &&
                        CFNumberGetValue(layer_num, kCFNumberIntType, &layer) && layer == 0 &&
                        CFNumberGetValue(pid_num, kCFNumberIntType, &owner)) {
                        switched = try_activate_mac_pid(owner, moonlight_pid);
                    }
                }
                CFRelease(windows);
                if (switched) return;
            }
            NSArray<NSRunningApplication *> *finders =
                [NSRunningApplication runningApplicationsWithBundleIdentifier:@"com.apple.finder"];
            if (finders.count > 0) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
                [finders.firstObject activateWithOptions:NSApplicationActivateIgnoringOtherApps];
#pragma clang diagnostic pop
            }
        }
    });
}
#endif
#endif

static int check_context(void)
{
    @autoreleasepool {
        pthread_mutex_lock(&mutex);
        int is_connected = connected;
        pthread_mutex_unlock(&mutex);
        /* 使用进程管理器直接取得前台 PID：不依赖 NSWorkspace 主循环缓存，
         * 也不依赖可能失败的 AXFocusedApplication 查询。
         */
        pid_t focused_pid = 0;
        ProcessSerialNumber psn = {0, 0};
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        OSStatus focus_error = GetFrontProcess(&psn);
        if (focus_error == noErr) focus_error = GetProcessPID(&psn, &focused_pid);
#pragma clang diagnostic pop
        if (focus_error != noErr || focused_pid <= 0) {
            focused_pid = 0;
            static OSStatus last_focus_error = noErr;
            if (debug_enabled && focus_error != last_focus_error)
                fprintf(stderr, "[keyboard] foreground process query failed: %d\n", (int)focus_error);
            last_focus_error = focus_error;
        }
        NSRunningApplication *app = focused_pid > 0 ?
            [NSRunningApplication runningApplicationWithProcessIdentifier:focused_pid] : nil;
        int active = is_connected &&
            [[app bundleIdentifier] isEqualToString:@"com.moonlight-stream.Moonlight"];
        pid_t front_pid = [app processIdentifier];
        if (front_pid > 0 && ![[app bundleIdentifier] isEqualToString:@"com.moonlight-stream.Moonlight"]) {
            if (![app respondsToSelector:@selector(activationPolicy)] ||
                [(id)app activationPolicy] == NSApplicationActivationPolicyRegular) {
                previous_mac_pid = front_pid;
            }
        }
        if (debug_enabled && (front_pid != debug_front_pid || is_connected != debug_connection)) {
            fprintf(stderr, "[keyboard] foreground=%s pid=%d connected=%d active=%d\n",
                [[app bundleIdentifier] UTF8String] ?: "unknown", (int)front_pid,
                is_connected, active);
            debug_front_pid = front_pid;
            debug_connection = is_connected;
        }
        pid_t pid = active ? front_pid : 0;
        if (active != context_active || pid != target_pid) {
            release_state();
            context_active = active;
            target_pid = pid;
            /* 不接管进入前已经按住的修饰键，避免收到没有对应按下的松开事件。 */
            wait_neutral = active && physical_mods(
                CGEventSourceFlagsState(kCGEventSourceStateHIDSystemState)) != 0;
        }
        return context_active;
    }
}

/* Caps 操作与剪贴板请求独立交接，队列有界且不重放过期动作。 */
static int caps_capture(void)
{
    pthread_mutex_lock(&mutex);
    int ready = caps_enabled && caps_peer_ready && connected;
    pthread_mutex_unlock(&mutex);
    return ready;
}
static void queue_caps(unsigned action)
{
    if (!action) return;
    int notify = 0;
    pthread_mutex_lock(&mutex);
    if (caps_enabled && caps_peer_ready && connected && caps_count < 8) {
        unsigned tail = (caps_head + caps_count) % 8;
        caps_queue[tail] = (caps_request){action, target_pid, cb_caps_hid_now()};
        caps_count++;
        notify = 1;
        if (debug_enabled) fprintf(stderr, "[caps] %s queued\n", action == CB_CAPS_LONG ? "long" : "short");
    }
    pthread_mutex_unlock(&mutex);
    if (notify) wake_main_loop();
}
static void caps_changed(int down, uintptr_t device, uint64_t time)
{
    if (down < 0) { if (caps_hold.device == device) cb_caps_cancel(&caps_hold); return; }
    uint64_t now = cb_caps_hid_now();
    if (!check_context() || !caps_capture() || wait_neutral ||
        now < time || now - time > 250 ||
        physical_mods(CGEventSourceFlagsState(kCGEventSourceStateHIDSystemState))) {
        cb_caps_cancel(&caps_hold);
        return;
    }
    if (down) {
        for (unsigned i = 0; i < CB_KEY_COUNT; i++) if (state.held[i].down) return;
        cb_caps_press(&caps_hold, device, target_pid, time);
    } else queue_caps(cb_caps_release(&caps_hold, device, target_pid, time));
}
int cb_keyboard_caps_enabled(void) { return caps_enabled; }
void cb_keyboard_caps_ready(int ready)
{
    pthread_mutex_lock(&mutex);
    caps_peer_ready = ready && connected;
    if (!caps_peer_ready) caps_head = caps_count = 0;
    pthread_mutex_unlock(&mutex);
}
unsigned cb_keyboard_caps_take(void)
{
    pid_t pid = foreground_moonlight();
    uint64_t now = cb_caps_hid_now();
    unsigned action = 0;
    pthread_mutex_lock(&mutex);
    while (caps_count) {
        caps_request request = caps_queue[caps_head];
        caps_head = (caps_head + 1) % 8;
        caps_count--;
        if (connected && caps_peer_ready && caps_enabled && request.pid == pid && pid > 0 &&
            now >= request.time && now - request.time <= 500 &&
            !physical_mods(CGEventSourceFlagsState(kCGEventSourceStateHIDSystemState))) {
            action = request.action;
            break;
        }
    }
    pthread_mutex_unlock(&mutex);
    return action;
}

/*
 * 提取 Mac 原生亚像素滚动增量（单位：逻辑点）。
 * macOS 触控板事件在 FixedPtDeltaAxis*（16.16 定点）中保留亚像素分数（值为像素/10），
 * 当其与整数 PointDeltaAxis* 一致时优先使用定点数，确保极慢微滑不丢像素。
 */
static double extract_axis_points(CGEventRef event, CGEventField pt_field, CGEventField fix_field)
{
    double pt = (double)CGEventGetIntegerValueField(event, pt_field);
    double fix = CGEventGetDoubleValueField(event, fix_field) * 10.0;
    if (isfinite(fix) && fabs(fix) > 1e-6 && fabs(fix - pt) <= 1.5) {
        return fix;
    }
    return isfinite(pt) ? pt : 0.0;
}

static uint8_t extract_scroll_phase(CGEventRef event)
{
    int64_t sp = CGEventGetIntegerValueField(event, kCGScrollWheelEventScrollPhase);
    int64_t mp = CGEventGetIntegerValueField(event, kCGScrollWheelEventMomentumPhase);
    uint8_t phase = 0;
    if (sp == kCGScrollPhaseMayBegin || sp == kCGScrollPhaseBegan)
        phase |= CB_SCROLL_PHASE_TOUCH_BEGIN;
    if (sp == kCGScrollPhaseChanged)
        phase |= CB_SCROLL_PHASE_TOUCH_ACTIVE;
    if (sp == kCGScrollPhaseEnded || sp == kCGScrollPhaseCancelled)
        phase |= CB_SCROLL_PHASE_TOUCH_END;
    if (mp == kCGMomentumScrollPhaseBegin || mp == kCGMomentumScrollPhaseContinue)
        phase |= CB_SCROLL_PHASE_MOMENTUM;
    if (mp == kCGMomentumScrollPhaseEnd)
        phase |= CB_SCROLL_PHASE_MOMENTUM_END;
    return phase;
}

static int primary_modifier(unsigned short key)
{
    return key == 54 || key == 55 || key == 56 || key == 58 ||
           key == 59 || key == 60 || key == 61 || key == 62;
}
static CGEventRef key_callback(CGEventTapProxy proxy, CGEventType type,
                               CGEventRef event, void *user)
{
    (void)user;
    @autoreleasepool {
        if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
            release_state();
            wait_neutral = 1;
            if (debug_enabled) fprintf(stderr, "[keyboard] tap disabled; enabling again\n");
            CGEventTapEnable(tap, true);
            return event;
        }
        if (CGEventGetIntegerValueField(event, kCGEventSourceUserData) == CB_SYNTHETIC_KEY_TAG) {
            return event;
        }
        if (type == kCGEventScrollWheel) {
            if (!smooth_scroll_enabled) return event;
            pthread_mutex_lock(&mutex);
            int peer_ready = smooth_peer_ready && connected;
            pthread_mutex_unlock(&mutex);
            if (!peer_ready || !check_context()) return event;
            /* 外接实体鼠标滚轮原样透传给 Moonlight，仅接管触控板连续滚动。 */
            if (!CGEventGetIntegerValueField(event, kCGScrollWheelEventIsContinuous)) return event;
            /* 接管无修饰键、Shift（精确横滚）及 Control（精确缩放）；Option/Command 仍透传。 */
            CGEventFlags flags = CGEventGetFlags(event);
            unsigned mods = physical_mods(flags);
            if (wait_neutral || (mods & ~(CB_MOD_SHIFT | CB_MOD_CONTROL)) != 0) {
                if (scroll_in_flight) {
                    scroll_in_flight = 0;
                    dispatch_scroll_event((cb_scroll_event){0, 0, CB_SCROLL_PHASE_STOP}, 1);
                }
                return event;
            }
            uint8_t phase = extract_scroll_phase(event);
            /* 按住 Control 缩放时屏蔽松手惯性，手指一停缩放即停，杜绝过冲。 */
            if (mods & CB_MOD_CONTROL) {
                if (phase & (CB_SCROLL_PHASE_MOMENTUM | CB_SCROLL_PHASE_MOMENTUM_END)) {
                    return NULL;
                }
                if (phase & CB_SCROLL_PHASE_TOUCH_END) {
                    scroll_in_flight = 0;
                    dispatch_scroll_event((cb_scroll_event){0, 0, CB_SCROLL_PHASE_STOP}, 0);
                    return NULL;
                }
            }
            double dir = scroll_invert ? 1.0 : -1.0;
            double dy_raw = extract_axis_points(event,
                kCGScrollWheelEventPointDeltaAxis1, kCGScrollWheelEventFixedPtDeltaAxis1);
            double dx_raw = extract_axis_points(event,
                kCGScrollWheelEventPointDeltaAxis2, kCGScrollWheelEventFixedPtDeltaAxis2);
            if (mods & CB_MOD_SHIFT) {
                /* macOS 按住 Shift 上下滚动时会自动把 Axis1 交换到 Axis2；
                 * 还原回纵向增量，让 Windows 收到平滑的 Shift+WM_MOUSEWHEEL 横向平移。 */
                if (fabs(dx_raw) > fabs(dy_raw)) {
                    dy_raw = dx_raw;
                }
                dx_raw = 0.0;
            }
            double dy_pts = dy_raw * scroll_scale * dir;
            double dx_pts = dx_raw * scroll_scale * dir;
            cb_scroll_event scroll_ev = {
                cb_scroll_fp_from_pts(dy_pts),
                cb_scroll_fp_from_pts(dx_pts),
                phase
            };
            if (scroll_ev.dy_fp != 0 || scroll_ev.dx_fp != 0 || scroll_ev.phase != 0) {
                scroll_in_flight = (scroll_ev.phase & CB_SCROLL_PHASE_MOMENTUM_END) ? 0 : 1;
                dispatch_scroll_event(scroll_ev, 0);
            }
            /* 已接管并直发 Windows 120Hz 引擎，不再让 Moonlight 重复转发粗糙滚轮。 */
            return NULL;
        }
        if (debug_enabled && debug_events == 0) {
            fprintf(stderr, "[keyboard] event tap received its first keyboard event\n");
            ++debug_events;
        }
        if (!check_context()) return event;
        CGEventFlags flags = CGEventGetFlags(event);
        unsigned physical = physical_mods(flags);
        unsigned short key = (unsigned short)CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode);
        int capture_caps = caps_capture();
        /* 实际计时来自 HID。吞掉系统锁定事件，避免又转发一次 Caps。 */
        if (capture_caps && key == 57) return NULL;
        if (capture_caps && (physical || type == kCGEventKeyDown)) cb_caps_cancel(&caps_hold);
        if (capture_caps) CGEventSetFlags(event, flags & ~kCGEventFlagMaskAlphaShift);
        if (wait_neutral) {
            if (physical == 0) {
                wait_neutral = 0;
                if (debug_enabled) fprintf(stderr, "[keyboard] modifiers released; mapping ready\n");
            }
            return event;
        }
        /* 正在从 Moonlight 切回 Mac 应用：吞掉剩余 Tab/松手事件，不向 Windows 泄漏按键。 */
        if (mac_cmd_tab_active) {
            if (!(physical & CB_MOD_COMMAND)) {
                mac_cmd_tab_active = 0;
                state.raw_mods = physical;
                state.command_used = 0;
                state.command_alt = 0;
                wait_neutral = (physical != 0);
            }
            return NULL;
        }
        /* 快捷热键 Control+Option+Tab：实时切换 Command+Tab 归属（Windows / macOS），不需重连。 */
        if (type == kCGEventKeyDown && key == CB_MAC_TAB &&
            physical == (CB_MOD_CONTROL | CB_MOD_OPTION)) {
            if (CGEventGetIntegerValueField(event, kCGKeyboardEventAutorepeat) == 0) {
                cmd_tab_windows = !cmd_tab_windows;
                printf("Hotkey toggled Command+Tab mode: %s.\n",
                    cmd_tab_windows ? "Windows (Alt+Tab)" : "macOS (native)");
            }
            state.held[CB_MAC_TAB] = (cb_held_key){1, 0, 1, CB_MAC_TAB, 0};
            return NULL;
        }
        /* 关闭 Windows 切换模式时，让 Moonlight 让出前台锁并唤起 macOS 原生应用切换栏。 */
        if (!cmd_tab_windows && type == kCGEventKeyDown && key == CB_MAC_TAB &&
            (physical == CB_MOD_COMMAND || physical == (CB_MOD_COMMAND | CB_MOD_SHIFT))) {
            state.command_used = 1;
            state.command_alt = 0;
            sync_mods(proxy, 0, 0);
            mac_cmd_tab_active = 1;
            cb_activate_mac_app(target_pid, (physical & CB_MOD_SHIFT) != 0, previous_mac_pid);
            return NULL;
        }
        int kind = type == kCGEventFlagsChanged ? CB_KEY_FLAGS :
                   type == kCGEventKeyDown ? CB_KEY_DOWN : CB_KEY_UP;
        cb_key_result result = cb_key_process(&state, kind, key, physical);
        if (debug_enabled && debug_events < 80 &&
            (type == kCGEventFlagsChanged || result.paste_request ||
             (physical & CB_MOD_COMMAND &&
              (key == CB_MAC_A || key == CB_MAC_C || key == CB_MAC_Z ||
               key == CB_MAC_S || key == CB_MAC_F || key == CB_MAC_X ||
               key == CB_MAC_T || key == CB_MAC_R)))) {
            ++debug_events;
            fprintf(stderr, "[keyboard] type=%d key=%u mods=%u output=%u before=%u after=%u paste=%d\n",
                kind, key, physical, result.key, result.before, result.after, result.paste_request);
        }
        /* 丢弃设备相关左右位，只保留 Caps Lock、Fn 和数字键盘属性。 */
        CGEventFlags extras = flags & (kCGEventFlagMaskAlphaShift |
            kCGEventFlagMaskSecondaryFn | kCGEventFlagMaskNumericPad);
        if (capture_caps) extras &= ~kCGEventFlagMaskAlphaShift;
        sync_mods(proxy, result.before, extras);
        if (result.paste_request) {
            int notify_paste = 0;
            pthread_mutex_lock(&mutex);
            if (paste_phase == 0) {
                paste_phase = 1;
                paste_pid = target_pid;
                notify_paste = 1;
            }
            pthread_mutex_unlock(&mutex);
            if (notify_paste) wake_main_loop();
        }
        if ((!result.suppress && type != kCGEventFlagsChanged) ||
            (type == kCGEventFlagsChanged && !primary_modifier(key))) {
            CGEventRef output = CGEventCreateCopy(event);
            if (output) {
                CGEventSetFlags(output, mapped_flags(result.before) | extras);
                if (result.key != key) {
                    CGEventSetIntegerValueField(output, kCGKeyboardEventKeycode, result.key);
                    CGEventKeyboardSetUnicodeString(output, 0, NULL);
                }
                post_event(proxy, output);
                CFRelease(output);
            }
        }
        sync_mods(proxy, result.after, extras);
        if (result.alt_tap) {
            /* 只有未参与组合的独立 Command 才补发 Alt 点击。 */
            sync_mods(proxy, result.after | CB_MOD_OPTION, extras);
            sync_mods(proxy, result.after, extras);
        }
        /* 原始事件已转换并按顺序投递，不能再让 Moonlight 收到第二份。 */
        return NULL;
    }
}

static void flush_navigation(void)
{
    pthread_mutex_lock(&mutex);
    unsigned short nav = navigation_key;
    pid_t nav_pid = navigation_pid;
    CFAbsoluteTime nav_time = navigation_time;
    navigation_key = 0;
    pthread_mutex_unlock(&mutex);
    int held = 0;
    for (unsigned i = 0; i < CB_KEY_COUNT; ++i) held |= state.held[i].down;
    /* 不把过期手势、切换窗口前的手势或带有其他按键的手势延迟注入。 */
    if (nav && nav_pid == target_pid && CFAbsoluteTimeGetCurrent() - nav_time <= 0.25 &&
        !wait_neutral && !held && !state.raw_mods &&
        !physical_mods(CGEventSourceFlagsState(kCGEventSourceStateHIDSystemState))) {
        sync_mods(NULL, CB_MOD_OPTION, 0);
        post_key(NULL, nav, 1, CB_MOD_OPTION);
        post_key(NULL, nav, 0, CB_MOD_OPTION);
        sync_mods(NULL, 0, 0);
        if (debug_enabled) fprintf(stderr, "[trackpad] navigation posted to Moonlight\n");
    }
}

static void nav_source_callback(void *info)
{
    (void)info;
    @autoreleasepool {
        if (check_context()) flush_navigation();
    }
}

static void timer_callback(CFRunLoopTimerRef timer, void *user)
{
    (void)timer; (void)user;
    if (!check_context()) return;
    if (caps_capture() && !wait_neutral && !physical_mods(CGEventSourceFlagsState(kCGEventSourceStateHIDSystemState)))
        queue_caps(cb_caps_tick(&caps_hold, target_pid, cb_caps_hid_now()));
    else cb_caps_cancel(&caps_hold);
    flush_navigation();
    pthread_mutex_lock(&mutex);
    int phase = paste_phase;
    int valid = connected && paste_pid == target_pid;
    if (phase == 3 || phase == 4) paste_phase = 0;
    pthread_mutex_unlock(&mutex);
    if (phase != 3 || !valid || wait_neutral) return;
    if (debug_enabled) fprintf(stderr, "[keyboard] paste ready; posting Shift+Insert using Windows clipboard\n");
    /* 无待同步文字，或所有待同步文字均已确认：使用 Windows 当前剪贴板。 */
    sync_mods(NULL, CB_MOD_SHIFT, 0);
    post_key(NULL, CB_MAC_INSERT, 1, CB_MOD_SHIFT);
    post_key(NULL, CB_MAC_INSERT, 0, CB_MOD_SHIFT);
    sync_mods(NULL, cb_key_desired_mods(&state), 0);
}

static void *event_thread(void *unused)
{
    (void)unused;
    @autoreleasepool {
        cb_key_reset(&state, redo_mode);
        event_source = CGEventSourceCreate(kCGEventSourceStatePrivate);
        CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) |
            CGEventMaskBit(kCGEventKeyUp) | CGEventMaskBit(kCGEventFlagsChanged);
        if (smooth_scroll_enabled) mask |= CGEventMaskBit(kCGEventScrollWheel);
        tap = CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap,
            kCGEventTapOptionDefault, mask, key_callback, NULL);
        CFRunLoopSourceRef source = tap ? CFMachPortCreateRunLoopSource(NULL, tap, 0) : NULL;
        CFRunLoopSourceContext nav_ctx = {0};
        nav_ctx.perform = nav_source_callback;
        CFRunLoopSourceRef wake_nav = CFRunLoopSourceCreate(NULL, 0, &nav_ctx);
        CFRunLoopTimerRef timer = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent(),
            0.05, 0, 0, timer_callback, NULL);
        int ok = event_source && tap && source && wake_nav && timer;
        if (ok && caps_enabled && cb_caps_hid_start(caps_changed) != 0) ok = 0;
        if (ok) {
            CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopCommonModes);
            CFRunLoopAddSource(CFRunLoopGetCurrent(), wake_nav, kCFRunLoopCommonModes);
            CFRunLoopAddTimer(CFRunLoopGetCurrent(), timer, kCFRunLoopCommonModes);
        }
        pthread_mutex_lock(&mutex);
        worker_loop = ok ? (CFRunLoopRef)CFRetain(CFRunLoopGetCurrent()) : NULL;
        nav_source = ok ? wake_nav : NULL;
        startup_status = ok ? 1 : -1;
        pthread_cond_signal(&started);
        pthread_mutex_unlock(&mutex);
        /* 分段运行并检查退出标记，避免初始化刚完成时 Stop 先于 Run 的竞态。 */
        while (ok) {
            pthread_mutex_lock(&mutex);
            int done = stopping;
            pthread_mutex_unlock(&mutex);
            if (done) break;
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
        }
        release_state();
        pthread_mutex_lock(&mutex);
        nav_source = NULL;
        pthread_mutex_unlock(&mutex);
        if (caps_enabled) cb_caps_hid_stop();
        if (tap) { CGEventTapEnable(tap, false); CFMachPortInvalidate(tap); }
        if (timer) { CFRunLoopTimerInvalidate(timer); CFRelease(timer); }
        if (wake_nav) { CFRunLoopSourceInvalidate(wake_nav); CFRelease(wake_nav); }
        if (source) CFRelease(source);
        if (tap) { CFRelease(tap); tap = NULL; }
        if (event_source) { CFRelease(event_source); event_source = NULL; }
        return NULL;
    }
}

static double parse_scroll_scale(void)
{
    const char *text = getenv("CB_SCROLL_SCALE");
    if (!text || !*text) return 1.0;
    char *end = NULL;
    double value = strtod(text, &end);
    if (!end || *end != '\0' || !isfinite(value) || value < 0.1 || value > 5.0) return 1.0;
    return value;
}

static void close_wake_pipe(void)
{
    if (wake_pipe[0] >= 0) { close(wake_pipe[0]); wake_pipe[0] = -1; }
    if (wake_pipe[1] >= 0) { close(wake_pipe[1]); wake_pipe[1] = -1; }
}

int cb_keyboard_init(int redo_shift_z)
{
    if (running) return 0;
    if (!AXIsProcessTrusted()) {
        fprintf(stderr, "Keyboard mapping needs macOS Accessibility permission.\n");
        return -1;
    }
    const char *debug = getenv("CB_KEYBOARD_DEBUG");
    debug_enabled = debug && strcmp(debug, "1") == 0;
    if (debug_enabled) fprintf(stderr, "[keyboard] diagnostics enabled; no clipboard text is logged\n");
    const char *swipe_option = getenv("CB_THREE_FINGER");
    const char *scroll_option = getenv("CB_SCROLL_LINES");
    const char *smooth_option = getenv("CB_SMOOTH_SCROLL");
    three_finger_enabled = swipe_option && strcmp(swipe_option, "1") == 0;
    smooth_scroll_enabled = (scroll_option && strcmp(scroll_option, "1") == 0) ||
                            (smooth_option && strcmp(smooth_option, "1") == 0);
    scroll_scale = parse_scroll_scale();
    const char *invert_option = getenv("CB_SCROLL_INVERT");
    scroll_invert = invert_option && strcmp(invert_option, "1") == 0;
    const char *cmd_tab_option = getenv("CB_CMD_TAB_WIN");
    cmd_tab_windows = !(cmd_tab_option && strcmp(cmd_tab_option, "0") == 0);
    mac_cmd_tab_active = 0;
    smooth_peer_ready = 0;
    scroll_in_flight = 0;
    scroll_head = scroll_count = 0;
    const char *caps_option = getenv("CB_CAPS_KEY");
    caps_enabled = caps_option && strcmp(caps_option, "1") == 0;
    caps_peer_ready = 0;
    caps_head = caps_count = 0;
    redo_mode = redo_shift_z;
    startup_status = 0;
    stopping = 0;
    if (pipe(wake_pipe) == 0) {
        for (int i = 0; i < 2; ++i) {
            int fl = fcntl(wake_pipe[i], F_GETFL, 0);
            if (fl >= 0) (void)fcntl(wake_pipe[i], F_SETFL, fl | O_NONBLOCK);
            (void)fcntl(wake_pipe[i], F_SETFD, FD_CLOEXEC);
        }
    } else {
        wake_pipe[0] = wake_pipe[1] = -1;
    }
    if (pthread_create(&worker, NULL, event_thread, NULL) != 0) {
        close_wake_pipe();
        return -1;
    }
    pthread_mutex_lock(&mutex);
    while (startup_status == 0) pthread_cond_wait(&started, &mutex);
    int ok = startup_status == 1;
    pthread_mutex_unlock(&mutex);
    running = 1;
    if (!ok) { cb_keyboard_close(); return -1; }
    if (three_finger_enabled) {
        if (cb_touch_start(touch_context, queue_touch_navigation, debug_enabled) != 0) {
            cb_keyboard_close();
            return -1;
        }
        puts("Raw three-finger navigation enabled (right=back, left=forward).");
    }
    if (smooth_scroll_enabled)
        printf("Smooth trackpad scrolling enabled (1:1 Mac scale=%.2f; waiting for Windows engine).\n", scroll_scale);
    if (caps_enabled)
        puts("Caps Lock physical listener enabled (short=Win+Space or caps off; hold 1s=toggle). Waiting for Windows readiness.");
    printf("Command+Tab startup: %s (toggle with Ctrl+Option+Tab).\n",
        cmd_tab_windows ? "Windows (Alt+Tab)" : "macOS (native)");
    puts("Keyboard mapping enabled for foreground Moonlight while connected.");
    return 0;
}
void cb_keyboard_close(void)
{
    if (!running) return;
    if (three_finger_enabled) cb_touch_stop();
    cb_keyboard_scroll_udp_set(-1, NULL, 0);
    pthread_mutex_lock(&mutex);
    connected = 0;
    smooth_peer_ready = 0;
    scroll_head = scroll_count = 0;
    stopping = 1;
    if (worker_loop) { CFRunLoopStop(worker_loop); CFRunLoopWakeUp(worker_loop); }
    pthread_mutex_unlock(&mutex);
    pthread_join(worker, NULL);
    if (worker_loop) { CFRelease(worker_loop); worker_loop = NULL; }
    close_wake_pipe();
    running = 0;
}
void cb_keyboard_connected(int value)
{
    pthread_mutex_lock(&mutex);
    connected = value;
    caps_peer_ready = 0;
    caps_head = caps_count = 0;
    if (!value) {
        smooth_peer_ready = 0;
        scroll_head = scroll_count = 0;
        paste_phase = 0;
        navigation_key = 0;
    }
    pthread_mutex_unlock(&mutex);
    if (!value) cb_keyboard_scroll_udp_set(-1, NULL, 0);
}
void cb_keyboard_scroll_ready(int ready)
{
    pthread_mutex_lock(&mutex);
    smooth_peer_ready = ready && connected && smooth_scroll_enabled;
    if (!smooth_peer_ready) scroll_head = scroll_count = 0;
    pthread_mutex_unlock(&mutex);
}
void cb_keyboard_scroll_udp_set(int fd, const unsigned char token[CB_SCROLL_TOKEN_SIZE], int active)
{
    pthread_mutex_lock(&udp_mutex);
    scroll_udp_fd = fd;
    scroll_udp_active = active && fd >= 0 && token != NULL;
    if (scroll_udp_active) {
        memcpy(scroll_udp_token, token, CB_SCROLL_TOKEN_SIZE);
        scroll_udp_seq = 0;
    } else {
        memset(scroll_udp_token, 0, CB_SCROLL_TOKEN_SIZE);
        scroll_udp_seq = 0;
    }
    pthread_mutex_unlock(&udp_mutex);
}
int cb_keyboard_scroll_take(cb_scroll_event *out)
{
    if (!out) return 0;
    int got = 0;
    pthread_mutex_lock(&mutex);
    if (scroll_count > 0) {
        *out = scroll_queue[scroll_head];
        scroll_head = (scroll_head + 1u) % CB_SCROLL_QUEUE_CAP;
        scroll_count--;
        got = 1;
    }
    pthread_mutex_unlock(&mutex);
    return got;
}
int cb_keyboard_wake_fd(void)
{
    return wake_pipe[0];
}
void cb_keyboard_wake_drain(void)
{
    int fd = wake_pipe[0];
    if (fd < 0) return;
    unsigned char buf[64];
    while (read(fd, buf, sizeof(buf)) > 0) { }
}
int cb_keyboard_take_paste(void)
{
    /* 部分系统的底层输入源需要主 CFRunLoop；无需创建 NSApplication 或抢焦点。 */
    if (three_finger_enabled) CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.001, false);
    pthread_mutex_lock(&mutex);
    int take = paste_phase == 1;
    if (take) paste_phase = 2;
    pthread_mutex_unlock(&mutex);
    return take;
}
void cb_keyboard_finish_paste(int success)
{
    pthread_mutex_lock(&mutex);
    if (paste_phase == 2) paste_phase = success ? 3 : 4;
    pthread_mutex_unlock(&mutex);
}
