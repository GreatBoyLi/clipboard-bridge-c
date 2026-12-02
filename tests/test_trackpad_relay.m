#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#include <assert.h>
#include <math.h>
#include <netinet/in.h>
#include <sys/socket.h>
/* 模拟主线程不运行事件循环时的旧缓存，以及直接前台进程查询。 */
@interface TestApp : NSObject
@property pid_t pid;
+ (instancetype)runningApplicationWithProcessIdentifier:(pid_t)pid;
- (NSString *)bundleIdentifier;
- (pid_t)processIdentifier;
@end
@implementation TestApp
+ (instancetype)runningApplicationWithProcessIdentifier:(pid_t)pid {
    TestApp *app = [TestApp new]; app.pid = pid; return app;
}
- (NSString *)bundleIdentifier { return self.pid == 200 ? @"com.moonlight-stream.Moonlight" : @"com.apple.Terminal"; }
- (pid_t)processIdentifier { return self.pid; }
@end
@interface TestWorkspace : NSObject
+ (instancetype)sharedWorkspace;
- (TestApp *)frontmostApplication;
@end
@implementation TestWorkspace
+ (instancetype)sharedWorkspace { return [TestWorkspace new]; }
- (TestApp *)frontmostApplication { return [TestApp runningApplicationWithProcessIdentifier:100]; }
@end
static int focus_pid = 100, query_fail;
static CGEventFlags test_flags(CGEventSourceStateID state) { (void)state; return 0; }
#define CGEventSourceFlagsState test_flags
/* 模拟直接进程查询，前台 PID 会变化，不受旧工作区缓存影响。 */
static OSErr test_front(ProcessSerialNumber *psn) {
    if (query_fail) return procNotFound;
    psn->highLongOfPSN = 0;
    psn->lowLongOfPSN = (UInt32)focus_pid;
    return noErr;
}
static OSStatus test_process_pid(const ProcessSerialNumber *psn, pid_t *pid) {
    *pid = (pid_t)psn->lowLongOfPSN; return noErr;
}
#define GetFrontProcess test_front
#define GetProcessPID test_process_pid
#define NSRunningApplication TestApp
#define NSWorkspace TestWorkspace
/* 截获输出，不把测试按键发给任何真实应用。 */
static int emitted, reject_alt = 1;
static unsigned short emitted_keys[32];
static CGEventFlags emitted_flags[32];
static CGEventType emitted_types[32];
static void record_event(CGEventRef event) {
    assert(emitted < 32);
    CGEventFlags flags = CGEventGetFlags(event);
    if (reject_alt) assert(!(flags & kCGEventFlagMaskAlternate));
    emitted_keys[emitted] = (unsigned short)CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode);
    emitted_flags[emitted] = flags;
    emitted_types[emitted++] = CGEventGetType(event);
}
static void test_post(CGEventTapProxy proxy, CGEventRef event) { (void)proxy; record_event(event); }
static void test_post_pid(pid_t pid, CGEventRef event) { assert(pid == 200); record_event(event); }
#define CGEventTapPostEvent test_post
#define CGEventPostToPid test_post_pid
#include "../src/keyboard_macos.m"

int main(void) {
    @autoreleasepool {
        focus_pid = 200; cb_keyboard_connected(1);
        event_source = CGEventSourceCreate(kCGEventSourceStatePrivate);
        assert(event_source); assert(check_context());
        reject_alt = 0;

        /* 1. 三指前进/后退导航（含即时唤醒路径与防误触门控）。 */
        assert(touch_context() == 200);
        three_finger_enabled = 1; queue_touch_navigation(123, 200);
        assert(navigation_key == 123 && navigation_pid == 200);
        nav_source_callback(NULL);
        assert(emitted == 4);
        assert(emitted_keys[0] == 58 && emitted_types[0] == kCGEventFlagsChanged);
        assert(emitted_flags[0] & kCGEventFlagMaskAlternate);
        assert(emitted_keys[1] == 123 && emitted_types[1] == kCGEventKeyDown);
        assert(emitted_keys[2] == 123 && emitted_types[2] == kCGEventKeyUp);
        assert(emitted_keys[3] == 58 && emitted_flags[3] == 0);
        emitted = 0;
        focus_pid = 100; assert(touch_context() == 0);
        focus_pid = 200;
        navigation_key = 124; navigation_pid = 200;
        navigation_time = CFAbsoluteTimeGetCurrent() - 1;
        timer_callback(NULL, NULL); assert(emitted == 0); /* 不执行过期手势 */
        navigation_key = 124; navigation_pid = 201;
        navigation_time = CFAbsoluteTimeGetCurrent();
        timer_callback(NULL, NULL); assert(emitted == 0); /* 不发送给另一会话 */
        state.raw_mods = CB_MOD_CONTROL;
        navigation_key = 124; navigation_pid = 200;
        navigation_time = CFAbsoluteTimeGetCurrent();
        timer_callback(NULL, NULL); assert(emitted == 0); /* 防止组合成 Alt+Ctrl */
        cb_key_reset(&state, 0);

        /* 2. 未启用或 Windows 未就绪时，所有滚动事件必须原样透传给 Moonlight。 */
        smooth_scroll_enabled = 0;
        cb_keyboard_scroll_ready(0);
        {
            CGEventRef ev = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, -6, 3, 0);
            assert(key_callback(NULL, kCGEventScrollWheel, ev, NULL) == ev);
            CFRelease(ev);
        }

        /* 3. 开启平滑滚动且对端就绪：触控板连续滚动被拦截并精准编码（含垂直+水平+阶段+方向开关）。 */
        smooth_scroll_enabled = 1;
        scroll_scale = 1.0;
        scroll_invert = 0;
        cb_keyboard_scroll_ready(1);
        {
            /* 非连续滚轮（外接鼠标）必须透传。 */
            CGEventRef mouse = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitLine, 1, -3, 0, 0);
            assert(key_callback(NULL, kCGEventScrollWheel, mouse, NULL) == mouse);
            CFRelease(mouse);

            /* 连续触控板垂直+水平滚动被拦截（返回 NULL）并进入 TCP 回退队列。 */
            CGEventRef pad = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, -5, 2, 0);
            CGEventSetIntegerValueField(pad, kCGScrollWheelEventScrollPhase, kCGScrollPhaseChanged);
            assert(key_callback(NULL, kCGEventScrollWheel, pad, NULL) == NULL);
            CFRelease(pad);

            /* 连续第二帧同相滚动自动合并，保留总位移不丢步（默认反转以匹配 Windows 方向）。 */
            CGEventRef pad2 = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, -3, 1, 0);
            CGEventSetIntegerValueField(pad2, kCGScrollWheelEventScrollPhase, kCGScrollPhaseChanged);
            assert(key_callback(NULL, kCGEventScrollWheel, pad2, NULL) == NULL);
            CFRelease(pad2);

            cb_scroll_event got = {0};
            assert(cb_keyboard_scroll_take(&got) == 1);
            assert(got.dy_fp == cb_scroll_fp_from_pts(8.0));
            assert(got.dx_fp == cb_scroll_fp_from_pts(-3.0));
            assert(got.phase == CB_SCROLL_PHASE_TOUCH_ACTIVE);
            assert(cb_keyboard_scroll_take(&got) == 0);

            /* 开启 scroll_invert 后方向反转。 */
            scroll_invert = 1;
            CGEventRef inv = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, -4, 2, 0);
            CGEventSetIntegerValueField(inv, kCGScrollWheelEventScrollPhase, kCGScrollPhaseChanged);
            assert(key_callback(NULL, kCGEventScrollWheel, inv, NULL) == NULL);
            CFRelease(inv);
            assert(cb_keyboard_scroll_take(&got) == 1);
            assert(got.dy_fp == cb_scroll_fp_from_pts(-4.0));
            assert(got.dx_fp == cb_scroll_fp_from_pts(2.0));
            scroll_invert = 0;

            /* 按住 Shift 上下滚动时，macOS 会把位移换到 Axis2；必须还原为纵向增量走平滑引擎。 */
            CGEventRef shift_pan = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, 0, -6, 0);
            CGEventSetFlags(shift_pan, kCGEventFlagMaskShift);
            CGEventSetIntegerValueField(shift_pan, kCGScrollWheelEventScrollPhase, kCGScrollPhaseChanged);
            assert(key_callback(NULL, kCGEventScrollWheel, shift_pan, NULL) == NULL);
            CFRelease(shift_pan);
            assert(cb_keyboard_scroll_take(&got) == 1);
            assert(got.dy_fp == cb_scroll_fp_from_pts(6.0) && got.dx_fp == 0);

            /* 按住 Control 缩放时走精确缩放引擎，屏蔽松手惯性并在抬手时发 STOP。 */
            CGEventRef ctrl_zoom = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, -5, 0, 0);
            CGEventSetFlags(ctrl_zoom, kCGEventFlagMaskControl);
            CGEventSetIntegerValueField(ctrl_zoom, kCGScrollWheelEventScrollPhase, kCGScrollPhaseChanged);
            assert(key_callback(NULL, kCGEventScrollWheel, ctrl_zoom, NULL) == NULL);
            CFRelease(ctrl_zoom);
            assert(cb_keyboard_scroll_take(&got) == 1 && got.dy_fp == cb_scroll_fp_from_pts(5.0));

            CGEventRef ctrl_mom = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, -10, 0, 0);
            CGEventSetFlags(ctrl_mom, kCGEventFlagMaskControl);
            CGEventSetIntegerValueField(ctrl_mom, kCGScrollWheelEventMomentumPhase, kCGMomentumScrollPhaseContinue);
            assert(key_callback(NULL, kCGEventScrollWheel, ctrl_mom, NULL) == NULL);
            CFRelease(ctrl_mom);
            assert(cb_keyboard_scroll_take(&got) == 0); /* 缩放惯性被吞掉，不产生过冲 */

            CGEventRef ctrl_end = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, 0, 0, 0);
            CGEventSetFlags(ctrl_end, kCGEventFlagMaskControl);
            CGEventSetIntegerValueField(ctrl_end, kCGScrollWheelEventScrollPhase, kCGScrollPhaseEnded);
            assert(key_callback(NULL, kCGEventScrollWheel, ctrl_end, NULL) == NULL);
            CFRelease(ctrl_end);
            assert(cb_keyboard_scroll_take(&got) == 1 && got.phase == CB_SCROLL_PHASE_STOP);

            /* 按住 Command / Option 时仍透传给 Moonlight，并先发送可靠 STOP。 */
            CGEventRef warm = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, -2, 0, 0);
            assert(key_callback(NULL, kCGEventScrollWheel, warm, NULL) == NULL);
            CFRelease(warm);
            assert(cb_keyboard_scroll_take(&got) == 1);
            CGEventRef cmd_scroll = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, 4, 0, 0);
            CGEventSetFlags(cmd_scroll, kCGEventFlagMaskCommand);
            assert(key_callback(NULL, kCGEventScrollWheel, cmd_scroll, NULL) == cmd_scroll);
            CFRelease(cmd_scroll);
            assert(cb_keyboard_scroll_take(&got) == 1 && got.phase == CB_SCROLL_PHASE_STOP);

            /* 切走 Moonlight 前台时，自动发送 STOP 并对其他应用原样透传滚动。 */
            CGEventRef mom = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, -10, 0, 0);
            CGEventSetIntegerValueField(mom, kCGScrollWheelEventMomentumPhase, kCGMomentumScrollPhaseContinue);
            assert(key_callback(NULL, kCGEventScrollWheel, mom, NULL) == NULL);
            CFRelease(mom);
            focus_pid = 100;
            CGEventRef other = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, -4, 0, 0);
            assert(key_callback(NULL, kCGEventScrollWheel, other, NULL) == other);
            CFRelease(other);
            assert(cb_keyboard_scroll_take(&got) == 1 && got.phase == CB_SCROLL_PHASE_STOP);
            focus_pid = 200;
            assert(check_context());
        }

        /* 4. UDP 快车道直发验证：回调直接发出 28 字节认证数据报，不进 TCP 队列。 */
        {
            int pair[2];
            assert(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair) == 0);
            const unsigned char tok[CB_SCROLL_TOKEN_SIZE] = {9, 8, 7, 6, 5, 4, 3, 2};
            cb_keyboard_scroll_udp_set(pair[0], tok, 1);

            CGEventRef udp_ev = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, -7, -2, 0);
            CGEventSetIntegerValueField(udp_ev, kCGScrollWheelEventScrollPhase, kCGScrollPhaseBegan);
            assert(key_callback(NULL, kCGEventScrollWheel, udp_ev, NULL) == NULL);
            CFRelease(udp_ev);

            cb_scroll_event queued = {0};
            assert(cb_keyboard_scroll_take(&queued) == 0);
            unsigned char pkt[CB_SCROLL_UDP_SIZE];
            assert(recv(pair[1], pkt, sizeof(pkt), 0) == (ssize_t)sizeof(pkt));
            uint32_t seq = 0;
            cb_scroll_event decoded = {0};
            assert(cb_scroll_decode_udp(pkt, tok, &seq, &decoded) == 0);
            assert(seq == 1 && decoded.dy_fp == cb_scroll_fp_from_pts(7.0) &&
                   decoded.dx_fp == cb_scroll_fp_from_pts(2.0) &&
                   decoded.phase == CB_SCROLL_PHASE_TOUCH_BEGIN);

            cb_keyboard_scroll_udp_set(-1, NULL, 0);
            close(pair[0]);
            close(pair[1]);
        }

        /* 5. 关闭三指或断线后不投递导航。 */
        three_finger_enabled = 0;
        queue_touch_navigation(123, 200); assert(navigation_key == 0);
        three_finger_enabled = 1;
        navigation_key = 124; navigation_pid = 200;
        navigation_time = CFAbsoluteTimeGetCurrent();
        cb_keyboard_connected(0); timer_callback(NULL, NULL);
        assert(emitted == 0);

        CFRelease(event_source); event_source = NULL;
        puts("Trackpad smooth scroll and gesture routing tests passed");
    }
}
