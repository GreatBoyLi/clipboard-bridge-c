#ifndef CB_SCROLL_ENGINE_H
#define CB_SCROLL_ENGINE_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/*
 * 端到端平滑滚动协议与 120Hz 去抖跟随数学引擎（纯可移植 C11）。
 *
 * Mac 端提取原生亚像素滚动增量与触摸/惯性阶段，经低延迟 UDP（或 TCP 回退）
 * 传输至 Windows；Windows 端按系统 SPI_GETWHEELSCROLLLINES / CHARS 归一化，
 * 以 120Hz 节拍高精度注入，不修改系统滚动行数设置。
 */

#define CB_SCROLL_UDP_SIZE 28u
#define CB_SCROLL_EVENT_BODY_SIZE 12u
#define CB_SCROLL_CAPS_BODY_SIZE 12u
#define CB_SCROLL_TOKEN_SIZE 8u

#define CB_SCROLL_FP_SCALE 256.0
#define CB_SCROLL_MAX_PTS 2560.0
#define CB_SCROLL_MAX_FP 655360

#define CB_SCROLL_CAP_SMOOTH 0x01u

/* 滚动阶段标记位（可按位组合，保留位必须为 0）。 */
#define CB_SCROLL_PHASE_TOUCH_BEGIN  0x01u
#define CB_SCROLL_PHASE_TOUCH_ACTIVE 0x02u
#define CB_SCROLL_PHASE_TOUCH_END    0x04u
#define CB_SCROLL_PHASE_MOMENTUM     0x08u
#define CB_SCROLL_PHASE_MOMENTUM_END 0x10u
#define CB_SCROLL_PHASE_STOP         0x20u
#define CB_SCROLL_PHASE_PROBE        0x80u
#define CB_SCROLL_PHASE_VALID_MASK   0xBFu

typedef struct {
    int32_t dy_fp; /* 1/256 Mac 点；正=向上滚，负=向下滚 */
    int32_t dx_fp; /* 1/256 Mac 点；沿用 Mac 符号，Windows 注入时取反 */
    uint8_t phase;
} cb_scroll_event;

static inline void cb_scroll_put32(unsigned char *p, uint32_t n)
{
    p[0] = (unsigned char)(n >> 24);
    p[1] = (unsigned char)(n >> 16);
    p[2] = (unsigned char)(n >> 8);
    p[3] = (unsigned char)n;
}

static inline uint32_t cb_scroll_get32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24)
         | ((uint32_t)p[1] << 16)
         | ((uint32_t)p[2] << 8)
         | ((uint32_t)p[3]);
}

static inline int32_t cb_scroll_fp_from_pts(double pts)
{
    if (!isfinite(pts)) {
        return 0;
    }
    if (pts > CB_SCROLL_MAX_PTS) {
        pts = CB_SCROLL_MAX_PTS;
    } else if (pts < -CB_SCROLL_MAX_PTS) {
        pts = -CB_SCROLL_MAX_PTS;
    }
    long long rounded = llround(pts * CB_SCROLL_FP_SCALE);
    if (rounded > CB_SCROLL_MAX_FP) {
        rounded = CB_SCROLL_MAX_FP;
    } else if (rounded < -CB_SCROLL_MAX_FP) {
        rounded = -CB_SCROLL_MAX_FP;
    }
    return (int32_t)rounded;
}

static inline int cb_scroll_token_equal(
    const unsigned char a[CB_SCROLL_TOKEN_SIZE],
    const unsigned char b[CB_SCROLL_TOKEN_SIZE]
)
{
    unsigned char diff = 0;
    for (size_t i = 0; i < CB_SCROLL_TOKEN_SIZE; ++i) {
        diff |= (unsigned char)(a[i] ^ b[i]);
    }
    return diff == 0;
}

static inline int cb_scroll_token_nonzero(const unsigned char token[CB_SCROLL_TOKEN_SIZE])
{
    unsigned char acc = 0;
    for (size_t i = 0; i < CB_SCROLL_TOKEN_SIZE; ++i) {
        acc |= token[i];
    }
    return acc != 0;
}

static inline void cb_scroll_encode_caps(
    unsigned char out[CB_SCROLL_CAPS_BODY_SIZE],
    const unsigned char token[CB_SCROLL_TOKEN_SIZE],
    uint16_t udp_port,
    uint8_t flags
)
{
    memcpy(out, token, CB_SCROLL_TOKEN_SIZE);
    out[8] = (unsigned char)(udp_port >> 8);
    out[9] = (unsigned char)(udp_port & 0xffu);
    out[10] = flags;
    out[11] = 0;
}

static inline int cb_scroll_decode_caps(
    const unsigned char in[CB_SCROLL_CAPS_BODY_SIZE],
    unsigned char token[CB_SCROLL_TOKEN_SIZE],
    uint16_t *udp_port,
    uint8_t *flags
)
{
    if (in[11] != 0 || (in[10] & (0xffu ^ CB_SCROLL_CAP_SMOOTH)) != 0) {
        return -1;
    }
    memcpy(token, in, CB_SCROLL_TOKEN_SIZE);
    *udp_port = (uint16_t)(((uint16_t)in[8] << 8) | (uint16_t)in[9]);
    *flags = in[10];
    if (*udp_port != 0 && !cb_scroll_token_nonzero(token)) {
        return -1;
    }
    return 0;
}

static inline void cb_scroll_encode_event(
    unsigned char out[CB_SCROLL_EVENT_BODY_SIZE],
    const cb_scroll_event *ev
)
{
    cb_scroll_put32(out, (uint32_t)ev->dy_fp);
    cb_scroll_put32(out + 4, (uint32_t)ev->dx_fp);
    out[8] = ev->phase;
    out[9] = 0;
    out[10] = 0;
    out[11] = 0;
}

static inline int cb_scroll_decode_event(
    const unsigned char in[CB_SCROLL_EVENT_BODY_SIZE],
    cb_scroll_event *ev
)
{
    if (in[9] != 0 || in[10] != 0 || in[11] != 0) {
        return -1;
    }
    if ((in[8] & (0xffu ^ CB_SCROLL_PHASE_VALID_MASK)) != 0) {
        return -1;
    }
    int32_t dy = (int32_t)cb_scroll_get32(in);
    int32_t dx = (int32_t)cb_scroll_get32(in + 4);
    if (dy > CB_SCROLL_MAX_FP || dy < -CB_SCROLL_MAX_FP ||
        dx > CB_SCROLL_MAX_FP || dx < -CB_SCROLL_MAX_FP) {
        return -1;
    }
    ev->dy_fp = dy;
    ev->dx_fp = dx;
    ev->phase = in[8];
    return 0;
}

static inline void cb_scroll_encode_udp(
    unsigned char out[CB_SCROLL_UDP_SIZE],
    const unsigned char token[CB_SCROLL_TOKEN_SIZE],
    uint32_t seq,
    const cb_scroll_event *ev
)
{
    memcpy(out, "CBS2", 4);
    memcpy(out + 4, token, CB_SCROLL_TOKEN_SIZE);
    cb_scroll_put32(out + 12, seq);
    cb_scroll_encode_event(out + 16, ev);
}

static inline int cb_scroll_decode_udp(
    const unsigned char in[CB_SCROLL_UDP_SIZE],
    const unsigned char expected_token[CB_SCROLL_TOKEN_SIZE],
    uint32_t *seq,
    cb_scroll_event *ev
)
{
    if (!cb_scroll_token_nonzero(expected_token)) {
        return -1;
    }
    if (memcmp(in, "CBS2", 4) != 0) {
        return -1;
    }
    if (!cb_scroll_token_equal(in + 4, expected_token)) {
        return -1;
    }
    if (cb_scroll_decode_event(in + 16, ev) != 0) {
        return -1;
    }
    *seq = cb_scroll_get32(in + 12);
    return 0;
}

/* 拒绝旧包或重复包，支持 32 位序号回绕。 */
static inline int cb_scroll_seq_accept(uint32_t *last_seq, uint32_t seq)
{
    if (seq == 0) {
        return 0;
    }
    if (*last_seq == 0) {
        *last_seq = seq;
        return 1;
    }
    int32_t diff = (int32_t)(seq - *last_seq);
    if (diff <= 0) {
        return 0;
    }
    *last_seq = seq;
    return 1;
}

typedef struct {
    double pending_y;
    double pending_x;
    double remainder_y;
    double remainder_x;
    double scale;
    int in_momentum;
    uint64_t last_input_ms;
} cb_scroll_engine;

static inline void cb_scroll_engine_init(cb_scroll_engine *e, double scale)
{
    memset(e, 0, sizeof(*e));
    if (!isfinite(scale) || scale < 0.1 || scale > 5.0) {
        scale = 1.0;
    }
    e->scale = scale;
}

static inline void cb_scroll_engine_stop(cb_scroll_engine *e)
{
    e->pending_y = 0.0;
    e->pending_x = 0.0;
    e->remainder_y = 0.0;
    e->remainder_x = 0.0;
    e->in_momentum = 0;
}

static inline double cb_scroll_clamp_pending(double value)
{
    if (!isfinite(value)) {
        return 0.0;
    }
    if (value > 4800.0) {
        return 4800.0;
    }
    if (value < -4800.0) {
        return -4800.0;
    }
    return value;
}

/*
 * 推入一条来自 Mac 的像素级滚动事件。
 *
 * 1:1 比例校准：Windows 现代应用按 120 WHEEL_DELTA = lines * (100/3) px 换算，
 * 故 1 Mac pt 对应 120 / (lines * 33.3333) = 3.6 / lines 个 WHEEL_DELTA 单位。
 * 无论 Windows 用户设置为 1 行、3 行还是 6 行，滚动像素均保持一致，
 * 且全程不修改系统滚动行数设置。
 */
static inline void cb_scroll_engine_push(
    cb_scroll_engine *e,
    const cb_scroll_event *ev,
    unsigned lines_v,
    unsigned chars_h,
    uint64_t now_ms
)
{
    if (ev->phase & (CB_SCROLL_PHASE_STOP | CB_SCROLL_PHASE_TOUCH_BEGIN)) {
        cb_scroll_engine_stop(e);
    }
    if (ev->phase & CB_SCROLL_PHASE_STOP) {
        e->last_input_ms = now_ms;
        return;
    }

    double eff_v = (lines_v >= 1u && lines_v <= 100u) ? (double)lines_v : 3.0;
    double eff_h = (chars_h >= 1u && chars_h <= 100u) ? (double)chars_h : 3.0;
    double dy_pts = (double)ev->dy_fp / CB_SCROLL_FP_SCALE;
    double dx_pts = (double)ev->dx_fp / CB_SCROLL_FP_SCALE;
    double dy_w = dy_pts * (3.6 / eff_v) * e->scale;
    /* Windows MOUSEEVENTF_HWHEEL 正值向右滚动视口，与 macOS Axis2 方向相反。 */
    double dx_w = -dx_pts * (3.6 / eff_h) * e->scale;

    if ((dy_w > 0.0 && (e->pending_y < 0.0 || e->remainder_y < 0.0)) ||
        (dy_w < 0.0 && (e->pending_y > 0.0 || e->remainder_y > 0.0))) {
        e->pending_y = 0.0;
        e->remainder_y = 0.0;
    }
    if ((dx_w > 0.0 && (e->pending_x < 0.0 || e->remainder_x < 0.0)) ||
        (dx_w < 0.0 && (e->pending_x > 0.0 || e->remainder_x > 0.0))) {
        e->pending_x = 0.0;
        e->remainder_x = 0.0;
    }

    e->pending_y = cb_scroll_clamp_pending(e->pending_y + dy_w);
    e->pending_x = cb_scroll_clamp_pending(e->pending_x + dx_w);

    if (ev->phase & (CB_SCROLL_PHASE_TOUCH_BEGIN | CB_SCROLL_PHASE_TOUCH_ACTIVE)) {
        e->in_momentum = 0;
    } else if (ev->phase & CB_SCROLL_PHASE_MOMENTUM) {
        e->in_momentum = 1;
    } else if (ev->phase & CB_SCROLL_PHASE_MOMENTUM_END) {
        e->in_momentum = 0;
    }
    e->last_input_ms = now_ms;
}

static inline int cb_scroll_engine_active_ex(const cb_scroll_engine *e, int min_step)
{
    if (fabs(e->pending_y) > 1e-6 || fabs(e->pending_x) > 1e-6) {
        return 1;
    }
    if (min_step > 1 && (fabs(e->remainder_y) >= 2.0 || fabs(e->remainder_x) >= 2.0)) {
        return 1;
    }
    return 0;
}

static inline int cb_scroll_engine_active(const cb_scroll_engine *e)
{
    return cb_scroll_engine_active_ex(e, 1);
}

static inline int cb_scroll_step_axis_ex(
    double *pending,
    double *remainder,
    double alpha,
    int min_step,
    int flush_tail,
    int idle_long
)
{
    if (min_step < 1) {
        min_step = 1;
    }
    double step;
    if (fabs(*pending) <= 0.05) {
        step = *pending;
        *pending = 0.0;
    } else {
        step = (*pending) * alpha;
        *pending -= step;
    }
    double total = step + *remainder;
    int emit = 0;
    if (fabs(total) >= (double)min_step) {
        emit = (int)trunc(total);
        *remainder = total - (double)emit;
    } else {
        *remainder = total;
    }
    if (flush_tail && fabs(*pending) < 1e-6 && fabs(*remainder) >= 2.0) {
        int tail = (int)trunc(*remainder);
        emit += tail;
        *remainder -= (double)tail;
    }
    if (idle_long && fabs(*pending) < 1e-6) {
        if (fabs(*remainder) >= 0.5) {
            emit += (*remainder > 0.0) ? 1 : -1;
        }
        *remainder = 0.0;
    }
    return emit;
}

/*
 * 可配置节拍推进：
 *   - 浏览器/VS Code 等现代应用：120Hz、tau=14/22ms、min_step=1（亚像素极速跟手）；
 *   - Java Swing / JetBrains IDE（SunAwt*）：60Hz、tau=20/28ms、min_step=8
 *     （合并微增量，避免高频 ±1 空刷 EDT，同时保持 100% 总位移守恒）。
 */
static inline void cb_scroll_engine_step_ex(
    cb_scroll_engine *e,
    double dt_ms,
    uint64_t now_ms,
    double tau_touch_ms,
    double tau_momentum_ms,
    int min_step,
    int *out_v,
    int *out_h
)
{
    if (!isfinite(dt_ms) || dt_ms < 1.0) {
        dt_ms = 1.0;
    } else if (dt_ms > 50.0) {
        dt_ms = 50.0;
    }
    double tau_ms = e->in_momentum ? tau_momentum_ms : tau_touch_ms;
    double alpha = 1.0 - exp(-dt_ms / tau_ms);
    uint64_t idle_ms = now_ms >= e->last_input_ms ? (now_ms - e->last_input_ms) : 0u;
    int flush_tail = min_step > 1 && idle_ms >= 80u;
    int idle_long = idle_ms >= 250u;
    *out_v = cb_scroll_step_axis_ex(&e->pending_y, &e->remainder_y, alpha, min_step, flush_tail, idle_long);
    *out_h = cb_scroll_step_axis_ex(&e->pending_x, &e->remainder_x, alpha, min_step, flush_tail, idle_long);
}

static inline void cb_scroll_engine_step(
    cb_scroll_engine *e,
    double dt_ms,
    uint64_t now_ms,
    int *out_v,
    int *out_h
)
{
    cb_scroll_engine_step_ex(e, dt_ms, now_ms, 14.0, 22.0, 1, out_v, out_h);
}

/*
 * 整行模式：资源管理器等老式控件只按整行滚动，不满一行的滚轮量会被丢弃或攒成突然的跳动。
 * 每次只输出 quantum（= WHEEL_DELTA / 每格行数，即正好一行）的整数倍，
 * 余量保留到下一拍；停手后余量超过半行补一行，总距离误差不超过半行。
 */
static inline int cb_scroll_step_axis_quantized(
    double *pending,
    double *remainder,
    double alpha,
    int quantum,
    int flush_tail,
    int idle_long
)
{
    double step;
    if (fabs(*pending) <= 0.05) {
        step = *pending;
        *pending = 0.0;
    } else {
        step = (*pending) * alpha;
        *pending -= step;
    }
    double total = step + *remainder;
    int lines = (int)trunc(total / (double)quantum);
    int emit = lines * quantum;
    *remainder = total - (double)emit;
    if (flush_tail && fabs(*pending) < 1e-6 && fabs(*remainder) >= (double)quantum * 0.5) {
        int extra = *remainder > 0.0 ? quantum : -quantum;
        emit += extra;
        *remainder -= (double)extra;
    }
    if (idle_long && fabs(*pending) < 1e-6) *remainder = 0.0;
    return emit;
}

static inline int cb_scroll_engine_active_quantized(const cb_scroll_engine *e, int quantum)
{
    if (fabs(e->pending_y) > 1e-6 || fabs(e->pending_x) > 1e-6) return 1;
    double half = (double)quantum * 0.5;
    return fabs(e->remainder_y) >= half || fabs(e->remainder_x) >= half;
}

static inline void cb_scroll_engine_step_quantized(
    cb_scroll_engine *e,
    double dt_ms,
    uint64_t now_ms,
    int quantum_v,
    int quantum_h,
    int *out_v,
    int *out_h
)
{
    if (!isfinite(dt_ms) || dt_ms < 1.0) dt_ms = 1.0;
    else if (dt_ms > 50.0) dt_ms = 50.0;
    if (quantum_v < 1) quantum_v = 1;
    if (quantum_h < 1) quantum_h = 1;
    double tau_ms = e->in_momentum ? 28.0 : 20.0;
    double alpha = 1.0 - exp(-dt_ms / tau_ms);
    uint64_t idle_ms = now_ms >= e->last_input_ms ? (now_ms - e->last_input_ms) : 0u;
    int flush_tail = idle_ms >= 80u;
    int idle_long = idle_ms >= 250u;
    *out_v = cb_scroll_step_axis_quantized(&e->pending_y, &e->remainder_y, alpha, quantum_v, flush_tail, idle_long);
    *out_h = cb_scroll_step_axis_quantized(&e->pending_x, &e->remainder_x, alpha, quantum_h, flush_tail, idle_long);
}

/* 一行对应的 WHEEL_DELTA 单位：120 / 每格行数，向上取整，限制在 1~120。 */
static inline int cb_scroll_line_quantum(unsigned lines)
{
    if (lines < 1u || lines > 100u) lines = 3u;
    int q = (int)((120u + lines - 1u) / lines);
    return q < 1 ? 1 : q > 120 ? 120 : q;
}

/*
 * Ctrl 缩放模式：以标准单格 WHEEL_DELTA（120）为步进单位，
 * 每拍最多输出一格（±120），防止 draw.io/浏览器因微增量连发导致缩放失控；
 * 剩余未满一格的位移保留累加，反向或抬手时立即清零。
 */
static inline int cb_scroll_engine_zoom_active(const cb_scroll_engine *e, int step_size)
{
    if (step_size < 1) {
        step_size = 120;
    }
    return fabs(e->pending_y) > 1e-6 || fabs(e->remainder_y) >= (double)step_size;
}

static inline int cb_scroll_engine_step_zoom(cb_scroll_engine *e, int step_size)
{
    if (step_size < 1) {
        step_size = 120;
    }
    e->remainder_y += e->pending_y;
    e->pending_y = 0.0;
    e->pending_x = 0.0;
    e->remainder_x = 0.0;
    if (e->remainder_y >= (double)step_size) {
        e->remainder_y -= (double)step_size;
        return step_size;
    }
    if (e->remainder_y <= -(double)step_size) {
        e->remainder_y += (double)step_size;
        return -step_size;
    }
    return 0;
}

#endif /* CB_SCROLL_ENGINE_H */
