#include "scroll_engine.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * 120Hz 平滑滚动引擎与协议单元测试。
 * 纯内存计算，不修改任何 Windows/macOS 系统设置，不注入真实输入。
 */
static int drain_engine(cb_scroll_engine *e, uint64_t *now_ms, int *sum_v, int *sum_h)
{
    int ticks = 0;
    *sum_v = 0;
    *sum_h = 0;
    while (cb_scroll_engine_active(e) && ticks < 400) {
        int v = 0, h = 0;
        *now_ms += 8;
        cb_scroll_engine_step(e, 8.333, *now_ms, &v, &h);
        *sum_v += v;
        *sum_h += h;
        ++ticks;
    }
    return ticks;
}

int main(void)
{
    /* 1. 定点转换、限幅与非有限值保护。 */
    assert(cb_scroll_fp_from_pts(0.0) == 0);
    assert(cb_scroll_fp_from_pts(1.0) == 256);
    assert(cb_scroll_fp_from_pts(-0.5) == -128);
    assert(cb_scroll_fp_from_pts(10000.0) == CB_SCROLL_MAX_FP);
    assert(cb_scroll_fp_from_pts(-10000.0) == -CB_SCROLL_MAX_FP);
    assert(cb_scroll_fp_from_pts(NAN) == 0);
    assert(cb_scroll_fp_from_pts(INFINITY) == 0);

    /* 2. Caps / Event / UDP 编解码与篡改拒绝。 */
    const unsigned char token[CB_SCROLL_TOKEN_SIZE] = {1, 2, 3, 4, 5, 6, 7, 8};
    unsigned char caps_wire[CB_SCROLL_CAPS_BODY_SIZE];
    unsigned char out_token[CB_SCROLL_TOKEN_SIZE];
    uint16_t out_port = 0;
    uint8_t out_flags = 0;
    cb_scroll_encode_caps(caps_wire, token, 47321, CB_SCROLL_CAP_SMOOTH);
    assert(cb_scroll_decode_caps(caps_wire, out_token, &out_port, &out_flags) == 0);
    assert(memcmp(out_token, token, sizeof(token)) == 0);
    assert(out_port == 47321 && out_flags == CB_SCROLL_CAP_SMOOTH);
    caps_wire[11] = 1;
    assert(cb_scroll_decode_caps(caps_wire, out_token, &out_port, &out_flags) < 0);
    caps_wire[11] = 0;
    memset(caps_wire, 0, CB_SCROLL_TOKEN_SIZE);
    /* 非零端口不允许全零令牌。 */
    assert(cb_scroll_decode_caps(caps_wire, out_token, &out_port, &out_flags) < 0);

    cb_scroll_event ev = {cb_scroll_fp_from_pts(-12.5), cb_scroll_fp_from_pts(3.25),
                          CB_SCROLL_PHASE_TOUCH_ACTIVE};
    unsigned char udp_pkt[CB_SCROLL_UDP_SIZE];
    cb_scroll_encode_udp(udp_pkt, token, 42, &ev);
    uint32_t seq = 0;
    cb_scroll_event decoded = {0};
    assert(cb_scroll_decode_udp(udp_pkt, token, &seq, &decoded) == 0);
    assert(seq == 42 && decoded.dy_fp == ev.dy_fp && decoded.dx_fp == ev.dx_fp &&
           decoded.phase == CB_SCROLL_PHASE_TOUCH_ACTIVE);
    /* 错误令牌、错误魔数、未知阶段位必须被拒绝。 */
    unsigned char bad_token[CB_SCROLL_TOKEN_SIZE] = {1, 2, 3, 4, 5, 6, 7, 9};
    assert(cb_scroll_decode_udp(udp_pkt, bad_token, &seq, &decoded) < 0);
    udp_pkt[0] = 'X';
    assert(cb_scroll_decode_udp(udp_pkt, token, &seq, &decoded) < 0);
    cb_scroll_encode_udp(udp_pkt, token, 42, &ev);
    udp_pkt[16 + 8] = 0x40; /* 未定义保留阶段位 */
    assert(cb_scroll_decode_udp(udp_pkt, token, &seq, &decoded) < 0);

    /* 3. UDP 序号防重放与 32 位回绕。 */
    uint32_t last_seq = 0;
    assert(!cb_scroll_seq_accept(&last_seq, 0));
    assert(cb_scroll_seq_accept(&last_seq, 1));
    assert(!cb_scroll_seq_accept(&last_seq, 1));
    assert(cb_scroll_seq_accept(&last_seq, 5));
    assert(!cb_scroll_seq_accept(&last_seq, 4));
    last_seq = 0xfffffffeU;
    assert(cb_scroll_seq_accept(&last_seq, 0xffffffffU));
    assert(cb_scroll_seq_accept(&last_seq, 1U));

    /* 4. 1:1 比例校准：无论 Windows 设为 1/3/6 行，总物理像素位移保持一致。 */
    const unsigned line_settings[3] = {1, 3, 6};
    double pixel_totals[3] = {0};
    for (int i = 0; i < 3; ++i) {
        cb_scroll_engine e;
        cb_scroll_engine_init(&e, 1.0);
        uint64_t now = 1000;
        /* 模拟 100 像素向下滚动（分 10 帧，每帧 -10 Mac pt）。 */
        int total_v = 0, total_h = 0;
        for (int f = 0; f < 10; ++f) {
            cb_scroll_event step_ev = {cb_scroll_fp_from_pts(-10.0), 0, CB_SCROLL_PHASE_TOUCH_ACTIVE};
            cb_scroll_engine_push(&e, &step_ev, line_settings[i], 3, now);
            int v = 0, h = 0;
            now += 8;
            cb_scroll_engine_step(&e, 8.333, now, &v, &h);
            total_v += v;
            total_h += h;
        }
        int tail_v = 0, tail_h = 0;
        drain_engine(&e, &now, &tail_v, &tail_h);
        total_v += tail_v;
        total_h += tail_h;
        assert(total_h == 0);
        /* 换算回 Chrome/VS Code 逻辑像素：(delta / 120) * lines * (100/3) ≈ -100px。 */
        pixel_totals[i] = ((double)total_v / 120.0) * (double)line_settings[i] * (100.0 / 3.0);
        assert(fabs(pixel_totals[i] - (-100.0)) < 2.0);
    }

    /* 5. 横向滚动符号取反验证：Mac 负位移（向左拖看右侧）-> Windows 正 MOUSEEVENTF_HWHEEL。 */
    {
        cb_scroll_engine e;
        cb_scroll_engine_init(&e, 1.0);
        uint64_t now = 2000;
        cb_scroll_event h_ev = {0, cb_scroll_fp_from_pts(-50.0), CB_SCROLL_PHASE_TOUCH_ACTIVE};
        cb_scroll_engine_push(&e, &h_ev, 3, 3, now);
        int sum_v = 0, sum_h = 0;
        drain_engine(&e, &now, &sum_v, &sum_h);
        assert(sum_v == 0);
        /* -50pt * -(3.6 / 3) = +60 WHEEL_DELTA */
        assert(abs(sum_h - 60) <= 1);
    }

    /* 6. 极慢亚像素累计：连续 100 帧每帧 -0.25pt（总计 -25pt -> -30 单位）绝不丢步。 */
    {
        cb_scroll_engine e;
        cb_scroll_engine_init(&e, 1.0);
        uint64_t now = 3000;
        int sum_v = 0, sum_h = 0;
        for (int f = 0; f < 100; ++f) {
            cb_scroll_event tiny = {cb_scroll_fp_from_pts(-0.25), 0, CB_SCROLL_PHASE_TOUCH_ACTIVE};
            cb_scroll_engine_push(&e, &tiny, 3, 3, now);
            int v = 0, h = 0;
            now += 8;
            cb_scroll_engine_step(&e, 8.333, now, &v, &h);
            sum_v += v;
            sum_h += h;
        }
        int tv = 0, th = 0;
        drain_engine(&e, &now, &tv, &th);
        sum_v += tv;
        sum_h += th;
        assert(abs(sum_v - (-30)) <= 1 && sum_h == 0);
    }

    /* 7. 触板急停（TOUCH_BEGIN / STOP）与反向急停：必须瞬间清空残留惯性。 */
    {
        cb_scroll_engine e;
        cb_scroll_engine_init(&e, 1.0);
        uint64_t now = 4000;
        cb_scroll_event mom = {cb_scroll_fp_from_pts(-200.0), 0, CB_SCROLL_PHASE_MOMENTUM};
        cb_scroll_engine_push(&e, &mom, 3, 3, now);
        assert(e.in_momentum == 1 && cb_scroll_engine_active(&e));
        /* 手指刚轻触触控板（MayBegin，增量为 0），立即急停。 */
        cb_scroll_event touch = {0, 0, CB_SCROLL_PHASE_TOUCH_BEGIN};
        cb_scroll_engine_push(&e, &touch, 3, 3, now + 8);
        assert(!cb_scroll_engine_active(&e) && e.pending_y == 0.0 && e.in_momentum == 0);

        /* 反向滑动也必须立刻清空旧方向残留，绝不拖泥带水。 */
        cb_scroll_engine_push(&e, &mom, 3, 3, now + 16);
        cb_scroll_event rev = {cb_scroll_fp_from_pts(10.0), 0, CB_SCROLL_PHASE_TOUCH_ACTIVE};
        cb_scroll_engine_push(&e, &rev, 3, 3, now + 24);
        assert(e.pending_y > 0.0 && e.pending_y < 15.0);

        /* 离开 Moonlight / 断连发送 STOP 同样立即清空。 */
        cb_scroll_event stop = {0, 0, CB_SCROLL_PHASE_STOP};
        cb_scroll_engine_push(&e, &stop, 3, 3, now + 32);
        assert(!cb_scroll_engine_active(&e));
    }

    /* 8. JetBrains / Java Swing 60Hz 合并步长模式：避免高频 ±1 空刷，且总位移 100% 守恒。 */
    {
        cb_scroll_engine e;
        cb_scroll_engine_init(&e, 1.0);
        uint64_t now = 5000;
        int sum_v = 0, events_emitted = 0;
        for (int f = 0; f < 40; ++f) {
            cb_scroll_event micro = {cb_scroll_fp_from_pts(-1.0), 0, CB_SCROLL_PHASE_TOUCH_ACTIVE};
            cb_scroll_engine_push(&e, &micro, 3, 3, now);
            int v = 0, h = 0;
            now += 16;
            cb_scroll_engine_step_ex(&e, 16.667, now, 20.0, 28.0, 8, &v, &h);
            assert(h == 0);
            if (v != 0) {
                assert(abs(v) >= 8);
                sum_v += v;
                ++events_emitted;
            }
        }
        /* 停止输入后继续推进，余量应在 80ms 尾刷后完整释放。 */
        for (int t = 0; t < 40 && cb_scroll_engine_active_ex(&e, 8); ++t) {
            int v = 0, h = 0;
            now += 16;
            cb_scroll_engine_step_ex(&e, 16.667, now, 20.0, 28.0, 8, &v, &h);
            sum_v += v;
        }
        /* 40pt * 1.2 = -48 WHEEL_DELTA，发包数远少于 40 次。 */
        assert(abs(sum_v - (-48)) <= 1);
        assert(events_emitted > 0 && events_emitted <= 8);
    }

    /* 9. Ctrl 精确缩放模式：攒满标准 120 才触发 1 档，反向立即清零，不乱跳档。 */
    {
        cb_scroll_engine e;
        cb_scroll_engine_init(&e, 1.0);
        uint64_t now = 6000;
        /* 50pt * 1.2 = 60 < 120：不误触发。 */
        cb_scroll_event z1 = {cb_scroll_fp_from_pts(50.0), 0, CB_SCROLL_PHASE_TOUCH_ACTIVE};
        cb_scroll_engine_push(&e, &z1, 3, 3, now);
        assert(cb_scroll_engine_step_zoom(&e, 120) == 0);
        assert(!cb_scroll_engine_zoom_active(&e, 120));
        /* 再推 50pt 凑满 120：精准输出 +120（1 档）。 */
        cb_scroll_engine_push(&e, &z1, 3, 3, now + 16);
        assert(cb_scroll_engine_step_zoom(&e, 120) == 120);
        assert(cb_scroll_engine_step_zoom(&e, 120) == 0);
        /* 推 60 后立即反向推 -100pt（-120）：旧正向余量清零，立刻输出 -120。 */
        cb_scroll_engine_push(&e, &z1, 3, 3, now + 32);
        assert(cb_scroll_engine_step_zoom(&e, 120) == 0);
        cb_scroll_event zrev = {cb_scroll_fp_from_pts(-100.0), 0, CB_SCROLL_PHASE_TOUCH_ACTIVE};
        cb_scroll_engine_push(&e, &zrev, 3, 3, now + 48);
        assert(cb_scroll_engine_step_zoom(&e, 120) == -120);
        assert(!cb_scroll_engine_zoom_active(&e, 120));
    }

    /* 10. 整行模式（资源管理器等）：只输出整行的量，总距离误差不超过半行。 */
    assert(cb_scroll_line_quantum(3) == 40);
    assert(cb_scroll_line_quantum(1) == 120);
    assert(cb_scroll_line_quantum(6) == 20);
    assert(cb_scroll_line_quantum(7) == 18);
    assert(cb_scroll_line_quantum(0) == 40); /* 读取失败按 3 行 */
    {
        const double cases[][2] = {
            /* 输入总量（pt），期望输出（WHEEL_DELTA，系统 3 行/格 → 每行 40） */
            {-100.0, -120.0}, /* 正好 3 行 */
            {-50.0, -80.0},   /* 1.5 行：停手后补齐为 2 行 */
            {-30.0, -40.0},   /* 0.9 行：停手后补 1 行 */
            {-10.0, 0.0},     /* 0.3 行：不足半行舍去 */
        };
        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c) {
            cb_scroll_engine e;
            cb_scroll_engine_init(&e, 1.0);
            uint64_t now = 7000;
            int sum_v = 0;
            for (int f = 0; f < 10; ++f) {
                cb_scroll_event step_ev = {cb_scroll_fp_from_pts(cases[c][0] / 10.0), 0,
                                           CB_SCROLL_PHASE_TOUCH_ACTIVE};
                cb_scroll_engine_push(&e, &step_ev, 3, 3, now);
                int v = 0, h = 0;
                now += 16;
                cb_scroll_engine_step_quantized(&e, 16.667, now, 40, 40, &v, &h);
                assert(v % 40 == 0 && h == 0);
                sum_v += v;
            }
            for (int t = 0; t < 60 && cb_scroll_engine_active_quantized(&e, 40); ++t) {
                int v = 0, h = 0;
                now += 16;
                cb_scroll_engine_step_quantized(&e, 16.667, now, 40, 40, &v, &h);
                assert(v % 40 == 0);
                sum_v += v;
            }
            assert(sum_v == (int)cases[c][1]);
            assert(!cb_scroll_engine_active_quantized(&e, 40));
        }
    }

    puts("120Hz smooth scroll engine and protocol tests passed");
    return 0;
}
