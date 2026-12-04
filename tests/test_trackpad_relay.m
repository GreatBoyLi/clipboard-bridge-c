#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#include <assert.h>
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
static void test_post_pid(pid_t pid, CGEventRef event) { assert(pid == 200); record_event(event); }
#define CGEventTapPostEvent(p, e) assert(0)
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

        /* 2. 无论是否开启滚动行数控制，所有原生滚轮和触控板滚动事件都必须原样交给 Moonlight。 */
        scroll_lines_enabled = 1;
        {
            CGEventRef pad = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, -6, 3, 0);
            CGEventRef mouse = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitLine, 1, -3, 0, 0);
            CGEventRef ctrl_pad = CGEventCreateScrollWheelEvent2(event_source, kCGScrollEventUnitPixel, 2, 5, 0, 0);
            CGEventSetFlags(ctrl_pad, kCGEventFlagMaskControl);
            assert(key_callback(NULL, kCGEventScrollWheel, pad, NULL) == pad);
            assert(CGEventGetIntegerValueField(pad, kCGScrollWheelEventPointDeltaAxis1) == -6);
            assert(CGEventGetIntegerValueField(pad, kCGScrollWheelEventPointDeltaAxis2) == 3);
            assert(key_callback(NULL, kCGEventScrollWheel, mouse, NULL) == mouse);
            assert(key_callback(NULL, kCGEventScrollWheel, ctrl_pad, NULL) == ctrl_pad);
            CFRelease(pad);
            CFRelease(mouse);
            CFRelease(ctrl_pad);
            assert(emitted == 0);
        }

        /* 3. 未开启或无两指速度采样时，行数控制返回 0（恢复原值）。 */
        assert(cb_keyboard_scroll_lines() == 0);
        scroll_lines_enabled = 0;
        assert(cb_keyboard_scroll_lines() == 0);

        /* 4. 关闭三指或断线后不投递导航。 */
        three_finger_enabled = 0;
        queue_touch_navigation(123, 200); assert(navigation_key == 0);
        three_finger_enabled = 1;
        navigation_key = 124; navigation_pid = 200;
        navigation_time = CFAbsoluteTimeGetCurrent();
        cb_keyboard_connected(0); timer_callback(NULL, NULL);
        assert(emitted == 0);

        CFRelease(event_source); event_source = NULL;
        puts("Trackpad native scroll passthrough and gesture routing tests passed");
    }
}
