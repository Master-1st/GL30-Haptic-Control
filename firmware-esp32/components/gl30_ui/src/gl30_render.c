#include "gl30_demo.h"
#include "gl30_type.h"
#include "kk_oled.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

extern const uint8_t gl30_font_body[],gl30_font_title[],gl30_font_digits[],gl30_font_small[];
extern const uint16_t gl30_summit[466*466];
static const char *names_en[]={"Timer","Volume","Stopwatch","Alarm","Weather","Haptics","Settings","Calendar","Lighting"};
static const char *names_zh[]={"计时器","音量","秒表","闹钟","天气","手感","设置","日历","灯效调整"};
static const char *effects_en[]={"Context","Solid","Breathe","Flow"};
static const char *effects_zh[]={"随功能","常亮","呼吸","流动"};
static const char *color_names_en[]={"Orange","Gold","Green","Purple","Rose","Lemon"};
static const char *color_names_zh[]={"橙色","金色","绿色","紫色","玫红","浅柠黄"};
static const uint32_t colors[]={0xff9b51,0xffd166,0x91db9f,0xc29bff,0xf390b6,0xe5e99a};
static const uint32_t app_colors[]={0xffad68,0x8cdafa,0x8ad6c1,0xf5be84,0xefc78f,0xa8b7e0,0xb0c5d5,0x9bd4bb,0xffc77d};
static const uint32_t WHITE=0xf5f1e8, MUTED=0xa2acb4, BLUE=0x8cdafa, TRACK=0x26343d;
static int16_t offset_x;
static gl30_render_profile render_profile;
static uint8_t menu_render_mode;
void gl30_render_get_profile(gl30_render_profile *profile) { if(profile) *profile=render_profile; }
void gl30_render_set_menu_mode(uint8_t mode) { menu_render_mode=mode>2U?0U:mode; }
uint8_t gl30_render_get_menu_mode(void) { return menu_render_mode; }
static bool is_zh(const gl30_model *s) { return s->language==GL30_LANGUAGE_CHINESE; }
static const char *tr(const gl30_model *s,const char *en,const char *zh) { return is_zh(s)?zh:en; }
static const char *app_name(const gl30_model *s,int app) { return is_zh(s)?names_zh[app]:names_en[app]; }
static const char *effect_name(const gl30_model *s,int effect) { return is_zh(s)?effects_zh[effect]:effects_en[effect]; }
static const char *color_name(const gl30_model *s,int color) { return is_zh(s)?color_names_zh[color]:color_names_en[color]; }
static const char *feel_name(const gl30_model *s) {
    static const char *en[]={"Soft","Standard","Crisp"};
    static const char *zh[]={"轻柔","标准","清晰"};
    return is_zh(s)?zh[s->feel_profile]:en[s->feel_profile];
}
static uint16_t rgb(uint32_t c) { return (uint16_t)(((c>>19)&31)<<11 | ((c>>10)&63)<<5 | ((c>>3)&31)); }
static float bound(float v,float lo,float hi) { return v<lo?lo:v>hi?hi:v; }
static uint32_t dim(uint32_t c,float a) {
    return ((uint32_t)(((c>>16)&255)*a)<<16)|((uint32_t)(((c>>8)&255)*a)<<8)|(uint32_t)((c&255)*a);
}
#define GL30_Q4_SHIFT 4
#define GL30_Q4_ONE (1 << GL30_Q4_SHIFT)
#define GL30_Q4_HALF (GL30_Q4_ONE / 2)
#define GL30_AA_SHIFT 16

/*
 * The application renderer works in Q4 coordinates.  This keeps the
 * sub-pixel position used by the perspective menu while making the inner
 * raster loops integer-only.  The only reciprocal divisions are performed
 * once per primitive, never once per candidate pixel.
 *
 * These helpers are private to the fixed 466x466 scene below.  Current
 * call-sites keep Q4 pixel/endpoint deltas below 8000, so two squared
 * deltas sum to at most 128000000, below INT32_MAX.  Current ring radii
 * (including the AA margin) are below 3600 Q4 units.  AA interpolation is
 * evaluated only between its two edges, so (edge - distance) * inverse is
 * bounded by 255 << GL30_AA_SHIFT.  The bounds are intentionally local to
 * this application layout rather than a promise for arbitrary primitives.
 */
static int32_t q4_round(float value)
{
    return (int32_t)lroundf(value * (float)GL30_Q4_ONE);
}

static int32_t q4_floor(int32_t value)
{
    return value >= 0 ? value / GL30_Q4_ONE
                      : -(((-value) + GL30_Q4_ONE - 1) / GL30_Q4_ONE);
}

static int32_t q4_ceil(int32_t value)
{
    return value >= 0 ? (value + GL30_Q4_ONE - 1) / GL30_Q4_ONE
                      : -((-value) / GL30_Q4_ONE);
}

static int32_t q4_abs(int32_t value)
{
    return value < 0 ? -value : value;
}

static int q4_center_pixel(int32_t center_q4)
{
    return q4_floor(center_q4 + GL30_Q4_HALF);
}

static uint32_t aa_inverse(uint32_t span)
{
    return span == 0U ? 0U :
           ((uint32_t)255U << GL30_AA_SHIFT) / span;
}

static uint8_t aa_fall(uint32_t distance2, uint32_t solid2,
                       uint32_t edge2, uint32_t inverse)
{
    uint32_t value;

    if (distance2 <= solid2) return UINT8_MAX;
    if (distance2 >= edge2 || inverse == 0U) return 0U;
    value = ((edge2 - distance2) * inverse) >> GL30_AA_SHIFT;
    return (uint8_t)(value > UINT8_MAX ? UINT8_MAX : value);
}

static uint8_t aa_rise(uint32_t distance2, uint32_t edge2,
                       uint32_t solid2, uint32_t inverse)
{
    uint32_t value;

    if (distance2 <= edge2 || inverse == 0U) return 0U;
    if (distance2 >= solid2) return UINT8_MAX;
    value = ((distance2 - edge2) * inverse) >> GL30_AA_SHIFT;
    return (uint8_t)(value > UINT8_MAX ? UINT8_MAX : value);
}

static void blend_pixel(int x, int y, uint16_t color, uint8_t alpha)
{
    if (alpha != 0U) {
        OLED_BlendPixelRGB565((int16_t)(x + offset_x), (int16_t)y,
                              color, alpha);
    }
}

static void solid_hline(int left, int right, int y)
{
    if (left <= right) {
        OLED_DrawHLine((int16_t)(left + offset_x), (int16_t)y,
                       (uint16_t)(right - left + 1));
    }
}

static uint32_t distance2_q8(int32_t dx_q4, int32_t dy_q4);

static void blend_hspan(int left, int right, int y, uint16_t color,
                        uint8_t alpha)
{
    int x;

    if (alpha == 0U || left > right) return;
    if (alpha == UINT8_MAX) {
        OLED_SetColor(color, 0U);
        solid_hline(left, right, y);
        return;
    }
    for (x = left; x <= right; ++x) blend_pixel(x, y, color, alpha);
}

static void blend_vspan(int x, int top, int bottom, uint16_t color,
                        uint8_t alpha)
{
    int y;

    if (alpha == 0U || top > bottom) return;
    if (alpha == UINT8_MAX) {
        OLED_SetColor(color, 0U);
        OLED_DrawVLine((int16_t)(x + offset_x), (int16_t)top,
                       (uint16_t)(bottom - top + 1));
        return;
    }
    for (y = top; y <= bottom; ++y) blend_pixel(x, y, color, alpha);
}

/* Same Q4 capsule and AA law as line(), with the projection eliminated for
 * horizontal/vertical icon strokes. The long middle section has one alpha
 * per scanline/column; rounded endpoint tails keep the original distance. */
static bool line_axis_aligned(int32_t x1_q4, int32_t y1_q4,
                              int32_t x2_q4, int32_t y2_q4,
                              int left, int right, int top, int bottom,
                              uint32_t inner2, uint32_t outer2,
                              uint32_t inverse, uint16_t color)
{
    if (y1_q4 == y2_q4) {
        int32_t left_q4 = x1_q4 < x2_q4 ? x1_q4 : x2_q4;
        int32_t right_q4 = x1_q4 < x2_q4 ? x2_q4 : x1_q4;
        int center_left = q4_ceil(left_q4);
        int center_right = q4_floor(right_q4);
        int y;

        if (center_left < left) center_left = left;
        if (center_right > right) center_right = right;
        for (y = top; y <= bottom; ++y) {
            int32_t dy_q4 = (y << GL30_Q4_SHIFT) - y1_q4;
            uint8_t center_alpha = aa_fall((uint32_t)(dy_q4 * dy_q4),
                                           inner2, outer2, inverse);
            int x;

            blend_hspan(center_left, center_right, y, color, center_alpha);
            for (x = left; x < center_left; ++x) {
                uint8_t alpha = aa_fall(distance2_q8((x << GL30_Q4_SHIFT) - left_q4,
                                                     dy_q4),
                                        inner2, outer2, inverse);
                blend_pixel(x, y, color, alpha);
            }
            for (x = center_right + 1; x <= right; ++x) {
                uint8_t alpha = aa_fall(distance2_q8((x << GL30_Q4_SHIFT) - right_q4,
                                                     dy_q4),
                                        inner2, outer2, inverse);
                blend_pixel(x, y, color, alpha);
            }
        }
        return true;
    }
    if (x1_q4 == x2_q4) {
        int32_t top_q4 = y1_q4 < y2_q4 ? y1_q4 : y2_q4;
        int32_t bottom_q4 = y1_q4 < y2_q4 ? y2_q4 : y1_q4;
        int center_top = q4_ceil(top_q4);
        int center_bottom = q4_floor(bottom_q4);
        int x;

        if (center_top < top) center_top = top;
        if (center_bottom > bottom) center_bottom = bottom;
        for (x = left; x <= right; ++x) {
            int32_t dx_q4 = (x << GL30_Q4_SHIFT) - x1_q4;
            uint8_t center_alpha = aa_fall((uint32_t)(dx_q4 * dx_q4),
                                           inner2, outer2, inverse);
            int y;

            blend_vspan(x, center_top, center_bottom, color, center_alpha);
            for (y = top; y < center_top; ++y) {
                uint8_t alpha = aa_fall(distance2_q8(dx_q4,
                                                     (y << GL30_Q4_SHIFT) - top_q4),
                                        inner2, outer2, inverse);
                blend_pixel(x, y, color, alpha);
            }
            for (y = center_bottom + 1; y <= bottom; ++y) {
                uint8_t alpha = aa_fall(distance2_q8(dx_q4,
                                                     (y << GL30_Q4_SHIFT) - bottom_q4),
                                        inner2, outer2, inverse);
                blend_pixel(x, y, color, alpha);
            }
        }
        return true;
    }
    return false;
}

/* Find the horizontal half-span of a circle at one scanline.  Calls for a
 * pair of scanlines move outwards from the centre, so the cursor only ever
 * decrements.  The total work per primitive is therefore linear in radius. */
static bool circle_span_q4(int32_t radius_q4, int32_t dy_q4,
                           int32_t *cursor_q4, int32_t *span_q4)
{
    int32_t x;
    int32_t radius2;
    int32_t dy2;

    if (radius_q4 <= 0 || q4_abs(dy_q4) > radius_q4) {
        *span_q4 = 0;
        return false;
    }
    x = *cursor_q4 > radius_q4 ? radius_q4 : *cursor_q4;
    radius2 = radius_q4 * radius_q4;
    dy2 = dy_q4 * dy_q4;
    while (x > 0 && x * x + dy2 > radius2) {
        --x;
    }
    *cursor_q4 = x;
    *span_q4 = x;
    return true;
}

static void span_bounds(int32_t center_q4, int32_t span_q4,
                        int *left, int *right)
{
    *left = q4_ceil(center_q4 - span_q4);
    *right = q4_floor(center_q4 + span_q4);
    if (*left < 0) *left = 0;
    if (*right > 465) *right = 465;
}

static uint32_t distance2_q8(int32_t dx_q4, int32_t dy_q4)
{
    int32_t dx2 = dx_q4 * dx_q4;
    int32_t dy2 = dy_q4 * dy_q4;
    return (uint32_t)(dx2 + dy2);
}

static void draw_disc_row(int32_t center_q4, int32_t dy_q4,
                          int32_t outer_span_q4, bool inner_visible,
                          int32_t inner_span_q4, uint32_t inner2,
                          uint32_t outer2, uint32_t outer_inverse,
                          int y, uint16_t color)
{
    int outer_left;
    int outer_right;
    int inner_left = 0;
    int inner_right = -1;
    int x;

    span_bounds(center_q4, outer_span_q4, &outer_left, &outer_right);
    if (outer_left > outer_right) return;
    if (inner_visible) {
        span_bounds(center_q4, inner_span_q4, &inner_left, &inner_right);
        solid_hline(inner_left, inner_right, y);
    }
    if (inner_visible) {
        int edge_left = inner_left > outer_left ? inner_left : outer_left;
        int edge_right = inner_right < outer_right ? inner_right : outer_right;

        if (edge_left <= edge_right) {
            for (x = outer_left; x < edge_left; ++x) {
                uint32_t d2 = distance2_q8((x << GL30_Q4_SHIFT) - center_q4,
                                           dy_q4);
                uint8_t alpha = aa_fall(d2, inner2, outer2, outer_inverse);
                blend_pixel(x, y, color, alpha);
            }
            for (x = edge_right + 1; x <= outer_right; ++x) {
                uint32_t d2 = distance2_q8((x << GL30_Q4_SHIFT) - center_q4,
                                           dy_q4);
                uint8_t alpha = aa_fall(d2, inner2, outer2, outer_inverse);
                blend_pixel(x, y, color, alpha);
            }
        } else {
            for (x = outer_left; x <= outer_right; ++x) {
                uint32_t d2 = distance2_q8((x << GL30_Q4_SHIFT) - center_q4,
                                           dy_q4);
                uint8_t alpha = aa_fall(d2, inner2, outer2, outer_inverse);
                blend_pixel(x, y, color, alpha);
            }
        }
    } else {
        for (x = outer_left; x <= outer_right; ++x) {
            uint32_t d2 = distance2_q8((x << GL30_Q4_SHIFT) - center_q4,
                                       dy_q4);
            uint8_t alpha = aa_fall(d2, inner2, outer2, outer_inverse);
            blend_pixel(x, y, color, alpha);
        }
    }
}

static void raster_disc(float cx, float cy, float radius, uint16_t color)
{
    int32_t center_q4 = q4_round(cx);
    int32_t radius_q4 = q4_round(radius);
    int32_t cy_q4 = q4_round(cy);
    int32_t inner_q4;
    int32_t outer_q4;
    int32_t outer_cursor_up;
    int32_t outer_cursor_down;
    int32_t inner_cursor_up;
    int32_t inner_cursor_down;
    uint32_t inner2;
    uint32_t outer2;
    uint32_t outer_inverse;
    int center_y;
    int top;
    int bottom;
    int offset;

    if (radius_q4 <= 0) return;
    inner_q4 = radius_q4 > GL30_Q4_HALF ? radius_q4 - GL30_Q4_HALF : 0;
    outer_q4 = radius_q4 + GL30_Q4_HALF;
    inner2 = (uint32_t)inner_q4 * (uint32_t)inner_q4;
    outer2 = (uint32_t)outer_q4 * (uint32_t)outer_q4;
    outer_inverse = aa_inverse(outer2 - inner2);
    center_y = q4_center_pixel(cy_q4);
    top = (int)floorf(cy - radius - 1.0f);
    bottom = (int)ceilf(cy + radius + 1.0f);
    if (top < 0) top = 0;
    if (bottom > 465) bottom = 465;
    if (top > bottom) return;

    OLED_SetColor(color, 0U);
    outer_cursor_up = outer_q4;
    outer_cursor_down = outer_q4;
    inner_cursor_up = inner_q4;
    inner_cursor_down = inner_q4;
    for (offset = 0; offset <= (center_y - top > bottom - center_y ?
                                center_y - top : bottom - center_y); ++offset) {
        int y_up = center_y - offset;
        int y_down = center_y + offset;
        int32_t dy_q4;
        int32_t outer_span_q4;
        int32_t inner_span_q4;
        bool outer_visible;
        bool inner_visible;

        if (y_up >= top && y_up <= bottom) {
            dy_q4 = (y_up << GL30_Q4_SHIFT) - cy_q4;
            outer_visible = circle_span_q4(outer_q4, dy_q4,
                                           &outer_cursor_up, &outer_span_q4);
            inner_visible = circle_span_q4(inner_q4, dy_q4,
                                           &inner_cursor_up, &inner_span_q4);
            if (outer_visible) {
                draw_disc_row(center_q4, dy_q4, outer_span_q4,
                              inner_visible, inner_span_q4, inner2, outer2,
                              outer_inverse, y_up, color);
            }
        }
        if (y_down != y_up && y_down >= top && y_down <= bottom) {
            dy_q4 = (y_down << GL30_Q4_SHIFT) - cy_q4;
            outer_visible = circle_span_q4(outer_q4, dy_q4,
                                           &outer_cursor_down, &outer_span_q4);
            inner_visible = circle_span_q4(inner_q4, dy_q4,
                                           &inner_cursor_down, &inner_span_q4);
            if (outer_visible) {
                draw_disc_row(center_q4, dy_q4, outer_span_q4,
                              inner_visible, inner_span_q4, inner2, outer2,
                              outer_inverse, y_down, color);
            }
        }
    }
}

static uint8_t ring_alpha(uint32_t distance2, uint32_t inner_edge2,
                          uint32_t inner_solid2, uint32_t outer_solid2,
                          uint32_t outer_edge2, uint32_t inner_inverse,
                          uint32_t outer_inverse)
{
    if (distance2 <= inner_edge2) return 0U;
    if (distance2 < inner_solid2) {
        return aa_rise(distance2, inner_edge2, inner_solid2, inner_inverse);
    }
    if (distance2 <= outer_solid2) return UINT8_MAX;
    return aa_fall(distance2, outer_solid2, outer_edge2, outer_inverse);
}

static void draw_ring_interval(int left, int right, int y, int32_t center_q4,
                               int32_t dy_q4, uint32_t inner_edge2,
                               uint32_t inner_solid2, uint32_t outer_solid2,
                               uint32_t outer_edge2, uint32_t inner_inverse,
                               uint32_t outer_inverse, uint16_t color)
{
    int x;
    int run_start = -1;

    if (left < 0) left = 0;
    if (right > 465) right = 465;
    for (x = left; x <= right; ++x) {
        uint32_t d2 = distance2_q8((x << GL30_Q4_SHIFT) - center_q4, dy_q4);
        uint8_t alpha = ring_alpha(d2, inner_edge2, inner_solid2,
                                   outer_solid2, outer_edge2,
                                   inner_inverse, outer_inverse);
        if (alpha == UINT8_MAX) {
            if (run_start < 0) run_start = x;
        } else {
            if (run_start >= 0) {
                solid_hline(run_start, x - 1, y);
                run_start = -1;
            }
            blend_pixel(x, y, color, alpha);
        }
    }
    if (run_start >= 0) solid_hline(run_start, right, y);
}

static void raster_full_ring(float cx, float cy, float radius, float width,
                             uint16_t color)
{
    int32_t center_q4 = q4_round(cx);
    int32_t cy_q4 = q4_round(cy);
    int32_t radius_q4 = q4_round(radius);
    int32_t half_width_q4 = q4_round(width * 0.5f);
    int32_t inner_edge_q4 = radius_q4 - half_width_q4 - GL30_Q4_HALF;
    int32_t inner_solid_q4 = radius_q4 - half_width_q4 + GL30_Q4_HALF;
    int32_t outer_solid_q4 = radius_q4 + half_width_q4 - GL30_Q4_HALF;
    int32_t outer_edge_q4 = radius_q4 + half_width_q4 + GL30_Q4_HALF;
    int32_t outer_cursor_up;
    int32_t outer_cursor_down;
    int32_t inner_cursor_up;
    int32_t inner_cursor_down;
    uint32_t inner_edge2;
    uint32_t inner_solid2;
    uint32_t outer_solid2;
    uint32_t outer_edge2;
    uint32_t inner_inverse;
    uint32_t outer_inverse;
    int center_y;
    int top;
    int bottom;
    int offset;
    int32_t reference_cy_q4 = cy_q4;

    if (radius_q4 <= 0 || width <= 0.0f) return;
    if (inner_edge_q4 <= 0) {
        raster_disc(cx, cy, radius + width * 0.5f, color);
        return;
    }
    if (inner_solid_q4 < inner_edge_q4) inner_solid_q4 = inner_edge_q4;
    if (outer_solid_q4 < 0) outer_solid_q4 = 0;
    inner_edge2 = (uint32_t)inner_edge_q4 * (uint32_t)inner_edge_q4;
    inner_solid2 = (uint32_t)inner_solid_q4 * (uint32_t)inner_solid_q4;
    outer_solid2 = (uint32_t)outer_solid_q4 * (uint32_t)outer_solid_q4;
    outer_edge2 = (uint32_t)outer_edge_q4 * (uint32_t)outer_edge_q4;
    inner_inverse = aa_inverse(inner_solid2 - inner_edge2);
    outer_inverse = aa_inverse(outer_edge2 - outer_solid2);
    center_y = q4_center_pixel(cy_q4);
    top = (int)floorf(cy - (radius + width * 0.5f) - 1.0f);
    bottom = (int)ceilf(cy + (radius + width * 0.5f) + 1.0f);
    if (top < 0) top = 0;
    if (bottom > 465) bottom = 465;
    if (top > bottom) return;

    OLED_SetColor(color, 0U);
    outer_cursor_up = outer_edge_q4;
    outer_cursor_down = outer_edge_q4;
    inner_cursor_up = inner_edge_q4;
    inner_cursor_down = inner_edge_q4;
    for (offset = 0; offset <= (center_y - top > bottom - center_y ?
                                center_y - top : bottom - center_y); ++offset) {
        int y_up = center_y - offset;
        int y_down = center_y + offset;
        int32_t dy_q4;
        int32_t outer_span_q4;
        int32_t inner_span_q4;
        bool outer_visible;
        bool inner_visible;

        if (y_up >= top && y_up <= bottom) {
            int outer_left;
            int outer_right;
            dy_q4 = (y_up << GL30_Q4_SHIFT) - reference_cy_q4;
            outer_visible = circle_span_q4(outer_edge_q4, dy_q4,
                                           &outer_cursor_up, &outer_span_q4);
            inner_visible = circle_span_q4(inner_edge_q4, dy_q4,
                                           &inner_cursor_up, &inner_span_q4);
            if (outer_visible) {
                span_bounds(center_q4, outer_span_q4, &outer_left, &outer_right);
                if (inner_visible) {
                    int inner_left;
                    int inner_right;
                    span_bounds(center_q4, inner_span_q4,
                                &inner_left, &inner_right);
                    draw_ring_interval(outer_left, inner_left - 1, y_up,
                                       center_q4, dy_q4, inner_edge2,
                                       inner_solid2, outer_solid2, outer_edge2,
                                       inner_inverse, outer_inverse, color);
                    draw_ring_interval(inner_right + 1, outer_right, y_up,
                                       center_q4, dy_q4, inner_edge2,
                                       inner_solid2, outer_solid2, outer_edge2,
                                       inner_inverse, outer_inverse, color);
                } else {
                    draw_ring_interval(outer_left, outer_right, y_up,
                                       center_q4, dy_q4, inner_edge2,
                                       inner_solid2, outer_solid2, outer_edge2,
                                       inner_inverse, outer_inverse, color);
                }
            }
        }
        if (y_down != y_up && y_down >= top && y_down <= bottom) {
            int outer_left;
            int outer_right;
            dy_q4 = (y_down << GL30_Q4_SHIFT) - reference_cy_q4;
            outer_visible = circle_span_q4(outer_edge_q4, dy_q4,
                                           &outer_cursor_down, &outer_span_q4);
            inner_visible = circle_span_q4(inner_edge_q4, dy_q4,
                                           &inner_cursor_down, &inner_span_q4);
            if (outer_visible) {
                span_bounds(center_q4, outer_span_q4, &outer_left, &outer_right);
                if (inner_visible) {
                    int inner_left;
                    int inner_right;
                    span_bounds(center_q4, inner_span_q4,
                                &inner_left, &inner_right);
                    draw_ring_interval(outer_left, inner_left - 1, y_down,
                                       center_q4, dy_q4, inner_edge2,
                                       inner_solid2, outer_solid2, outer_edge2,
                                       inner_inverse, outer_inverse, color);
                    draw_ring_interval(inner_right + 1, outer_right, y_down,
                                       center_q4, dy_q4, inner_edge2,
                                       inner_solid2, outer_solid2, outer_edge2,
                                       inner_inverse, outer_inverse, color);
                } else {
                    draw_ring_interval(outer_left, outer_right, y_down,
                                       center_q4, dy_q4, inner_edge2,
                                       inner_solid2, outer_solid2, outer_edge2,
                                       inner_inverse, outer_inverse, color);
                }
            }
        }
    }
}

/* A rounded AA segment.  Projection uses a precomputed reciprocal and the
 * edge uses squared-distance interpolation, so no divide or sqrt is inside
 * the candidate-pixel loop. */
static void line(float x1, float y1, float x2, float y2,
                 float width, uint32_t c)
{
    float r = width * 0.5f;
    int32_t x1_q4 = q4_round(x1);
    int32_t y1_q4 = q4_round(y1);
    int32_t x2_q4 = q4_round(x2);
    int32_t y2_q4 = q4_round(y2);
    int32_t dx_q4 = x2_q4 - x1_q4;
    int32_t dy_q4 = y2_q4 - y1_q4;
    int32_t len2 = dx_q4 * dx_q4 + dy_q4 * dy_q4;
    int32_t radius_q4 = q4_round(r);
    int32_t inner_q4;
    int32_t outer_q4;
    uint32_t inner2;
    uint32_t outer2;
    uint32_t inverse;
    float inverse_len2;
    uint16_t color;
    int left = (int)floorf(fminf(x1, x2) - r - 1.0f);
    int right = (int)ceilf(fmaxf(x1, x2) + r + 1.0f);
    int top = (int)floorf(fminf(y1, y2) - r - 1.0f);
    int bottom = (int)ceilf(fmaxf(y1, y2) + r + 1.0f);
    int y;

    if (width <= 0.0f || radius_q4 <= 0) return;
    if (len2 == 0) {
        raster_disc(x1, y1, r, rgb(c));
        return;
    }
    if (left < 0) left = 0;
    if (right > 465) right = 465;
    if (top < 0) top = 0;
    if (bottom > 465) bottom = 465;
    if (left > right || top > bottom) return;

    inner_q4 = radius_q4 > GL30_Q4_HALF ? radius_q4 - GL30_Q4_HALF : 0;
    outer_q4 = radius_q4 + GL30_Q4_HALF;
    inner2 = (uint32_t)inner_q4 * (uint32_t)inner_q4;
    outer2 = (uint32_t)outer_q4 * (uint32_t)outer_q4;
    inverse = aa_inverse(outer2 - inner2);
    color = rgb(c);
    if (line_axis_aligned(x1_q4, y1_q4, x2_q4, y2_q4,
                          left, right, top, bottom,
                          inner2, outer2, inverse, color)) {
        return;
    }
    inverse_len2 = 1.0f / (float)len2;
    for (y = top; y <= bottom; ++y) {
        int x;
        int32_t py_q4 = y << GL30_Q4_SHIFT;
        for (x = left; x <= right; ++x) {
            int32_t px_q4 = x << GL30_Q4_SHIFT;
            int32_t rel_x = px_q4 - x1_q4;
            int32_t rel_y = py_q4 - y1_q4;
            int32_t dot = rel_x * dx_q4 + rel_y * dy_q4;
            uint32_t distance2;
            uint8_t alpha;

            if (dot <= 0) {
                distance2 = distance2_q8((int32_t)rel_x, (int32_t)rel_y);
            } else if (dot >= len2) {
                distance2 = distance2_q8((int32_t)(px_q4 - x2_q4),
                                         (int32_t)(py_q4 - y2_q4));
            } else {
                int32_t cross = rel_x * dy_q4 - rel_y * dx_q4;
                float cross_f = (float)cross;
                distance2 = (uint32_t)(cross_f * cross_f * inverse_len2 + 0.5f);
            }
            alpha = aa_fall(distance2, inner2, outer2, inverse);
            blend_pixel(x, y, color, alpha);
        }
    }
}

/* Partial arcs use a continuous incremental rotation.  Full rings use the
 * scanline path below, so this path is limited to icons and rounded caps. */
static void arc(float cx, float cy, float radius, float start, float sweep,
                float width, uint32_t color)
{
    float radius_abs;
    float step;
    float start_rad;
    float sweep_rad;
    float delta;
    float sine;
    float cosine;
    float step_sine;
    float step_cosine;
    float end_sine;
    float end_cosine;
    float px;
    float py;
    int segments;
    int i;

    if (sweep <= 0.0f || radius <= 0.0f || width <= 0.0f) return;
    if (sweep >= 360.0f) {
        raster_full_ring(cx, cy, radius, width, rgb(color));
        return;
    }
    radius_abs = fabsf(radius);
    /* Keep chord sagitta below roughly a quarter pixel.  The step is a
     * continuous float value, so large-radius arcs do not quantize to whole
     * degrees and small icons do not pay for unnecessary segments. */
    step = radius_abs > 1.0f ? sqrtf(2.0f / radius_abs) : 0.35f;
    if (step > 0.35f) step = 0.35f;
    sweep_rad = sweep * 0.01745329252f;
    segments = (int)ceilf(sweep_rad / step);
    if (segments < 1) segments = 1;
    delta = sweep_rad / (float)segments;
    start_rad = start * 0.01745329252f;
    sine = sinf(start_rad);
    cosine = cosf(start_rad);
    step_sine = sinf(delta);
    step_cosine = cosf(delta);
    end_sine = sinf(start_rad + sweep_rad);
    end_cosine = cosf(start_rad + sweep_rad);
    px = cx + radius * sine;
    py = cy - radius * cosine;
    for (i = 0; i < segments; ++i) {
        float next_sine;
        float next_cosine;
        float x;
        float y;

        if (i == segments - 1) {
            next_sine = end_sine;
            next_cosine = end_cosine;
        } else {
            next_sine = sine * step_cosine + cosine * step_sine;
            next_cosine = cosine * step_cosine - sine * step_sine;
        }
        x = cx + radius * next_sine;
        y = cy - radius * next_cosine;
        line(px, py, x, y, width, color);
        px = x;
        py = y;
        sine = next_sine;
        cosine = next_cosine;
    }
}

static void circle(float x, float y, float radius, uint32_t c)
{
    raster_disc(x, y, radius, rgb(c));
}

static gl30_type_face type_face(const uint8_t *font) {
    if(font==gl30_font_digits) return GL30_TYPE_DIGITS;
    if(font==gl30_font_title) return GL30_TYPE_TITLE;
    if(font==gl30_font_small) return GL30_TYPE_SMALL;
    return GL30_TYPE_BODY;
}
static void text(int x,int y,const char *str,const uint8_t *font,uint32_t color) {
    gl30_type_draw(type_face(font),x+offset_x,y,str,rgb(color));
}
static void centered(int y,const char *str,const uint8_t *font,uint32_t color) {
    int w=gl30_type_width(type_face(font),str); text((466-w)/2,y,str,font,color);
}
static void centered_at(int cx,int y,const char *str,const uint8_t *font,uint32_t color) {
    int w=gl30_type_width(type_face(font),str); text(cx-w/2,y,str,font,color);
}
static void calendar_day_at(int cx,int y,int day,uint32_t color) {
    char buf[12];
    snprintf(buf,sizeof(buf),"%d",day);
    centered_at(cx,y,buf,gl30_font_small,color);
}
static void centered_fit(int y,const char *str,const uint8_t *preferred,const uint8_t *fallback,
                         int max_width,uint32_t color) {
    const uint8_t *font=preferred;
    int w=gl30_type_width(type_face(font),str);
    if(w>max_width && fallback) {
        font=fallback;
        w=gl30_type_width(type_face(font),str);
    }
    /* Callers use short labels chosen to fit max_width even at the fallback
     * size. Do not mutate the strip clip window here: draw_scene owns it. */
    text((466-w)/2,y,str,font,color);
}
static void badge(int y,const char *str,uint32_t color) {
    int w=gl30_type_width(GL30_TYPE_BODY,str)+36;
    if(w>370) w=370;
    OLED_SetColor(rgb(dim(color,0.15f)),0); OLED_DrawRBox((int16_t)((466-w)/2+offset_x),(int16_t)y,(uint16_t)w,48,20);
    centered(y+6,str,gl30_font_body,color);
}
static void motor_status(const gl30_model *s) {
    static const char *en[]={"OFFLINE","CHECKING","ALIGN","READY","ACTIVE","FAULT","UNKNOWN"};
    static const char *zh[]={"电机失联","电机自检","电机待对齐","电机就绪","电机运行","电机故障","电机异常"};
    unsigned state=(unsigned)s->motor_state;
    if(state>GL30_MOTOR_INVALID) state=GL30_MOTOR_INVALID;
    const char *label=is_zh(s)?zh[state]:en[state];
    uint32_t color=state==GL30_MOTOR_FAULT || state==GL30_MOTOR_INVALID?0xff677b:
        (state==GL30_MOTOR_READY || state==GL30_MOTOR_ACTIVE?BLUE:MUTED);
    int x=(466-gl30_type_width(GL30_TYPE_SMALL,label)-14)/2;
    circle((float)(x+3),443,2.5f,color);
    text(x+14,432,label,gl30_font_small,color);
}
static const float oct_sin[8]={0.0f,0.70710678f,1.0f,0.70710678f,0.0f,-0.70710678f,-1.0f,-0.70710678f};
static const float oct_cos[8]={1.0f,0.70710678f,0.0f,-0.70710678f,-1.0f,-0.70710678f,0.0f,0.70710678f};
static void icon(int app,float x,float y,float scale,uint32_t c) {
    float w=fmaxf(1.4f,2.5f*scale);
#define L(a,b,d,e) line(x+(a)*scale,y+(b)*scale,x+(d)*scale,y+(e)*scale,w,c)
#define A(a,b,r,start,sweep) arc(x+(a)*scale,y+(b)*scale,(r)*scale,start,sweep,w,c)
    switch(app) {
    case GL30_TIMER:
        L(-13,-17,13,-17); L(-13,17,13,17);
        L(-10,-17,-10,-10); L(10,-17,10,-10);
        L(-10,-10,10,10); L(10,-10,-10,10);
        L(-10,10,-10,17); L(10,10,10,17); break;
    case GL30_STOPWATCH:
        A(0,2,16,0,360); L(-6,-21,6,-21); L(0,-20,0,-15); L(12,-13,16,-17);
        L(0,2,0,-8); L(0,2,8,6); break;
    case GL30_VOLUME:
        L(-19,-5,-11,-5); L(-19,5,-11,5); L(-19,-5,-19,5); L(-11,-5,0,-15);
        L(0,-15,0,15); L(0,15,-11,5); A(0,0,10,52,76); A(0,0,18,45,90); break;
    case GL30_ALARM:
        A(0,1,15,0,360); L(0,1,0,-7); L(0,1,6,4); L(-11,14,-15,19); L(11,14,15,19);
        A(-12,-13,7,255,100); A(12,-13,7,5,100); break;
    case GL30_WEATHER:
        A(-5,-6,10,0,360); for(int i=0;i<8;i++) { L(-5+14*oct_sin[i],-6+14*oct_cos[i],-5+18*oct_sin[i],-6+18*oct_cos[i]); }
        L(-10,15,17,15); A(12,7,8,275,230); A(-1,7,9,255,200); break;
    case GL30_FEEL:
        for(int i=0;i<5;i++) { float p=-18.0f+i*9.0f,h=i%2?17.0f:7.0f; L(p,-h,p,h); } break;
    case GL30_SETTINGS:
        A(0,0,13,0,360); A(0,0,5,0,360);
        for(int i=0;i<8;i++) { L(13*oct_sin[i],13*oct_cos[i],19*oct_sin[i],19*oct_cos[i]); } break;
    case GL30_CALENDAR:
        L(-17,-14,17,-14); L(-17,17,17,17); L(-17,-14,-17,17); L(17,-14,17,17);
        L(-17,-5,17,-5); L(-8,-19,-8,-10); L(8,-19,8,-10);
        circle(x-7*scale,y+4*scale,2*scale,c); circle(x+6*scale,y+4*scale,2*scale,c);
        circle(x-7*scale,y+11*scale,2*scale,c); break;
    case GL30_LIGHTING:
        A(0,-4,13,225,270); L(-9,5,-6,12); L(9,5,6,12); L(-6,12,6,12); L(-4,18,4,18); break;
    }
#undef L
#undef A
}

/* Fast menu-only icon primitives.  The normal app pages keep the antialiased
 * vector renderer; the continuously moving carousel instead uses midpoint
 * arcs/Bresenham strokes.  That removes read-modify-write AA traffic to the
 * PSRAM framebuffer while preserving continuous geometric scaling. */
static int menu_stroke_count(float scale) {
    return scale >= 2.5f ? 3 : scale >= 1.35f ? 2 : 1;
}
static void menu_fast_line(float x0,float y0,float x1,float y1,float scale,uint32_t c) {
    int x0i=(int)lroundf(x0+offset_x),y0i=(int)lroundf(y0);
    int x1i=(int)lroundf(x1+offset_x),y1i=(int)lroundf(y1);
    int count=menu_stroke_count(scale);
    OLED_SetColor(rgb(c),0);
    int first=-(count/2);
    if(abs(x1i-x0i)>=abs(y1i-y0i)) {
        for(int n=0;n<count;n++) { int o=first+n; OLED_DrawLine((int16_t)x0i,(int16_t)(y0i+o),(int16_t)x1i,(int16_t)(y1i+o)); }
    } else {
        for(int n=0;n<count;n++) { int o=first+n; OLED_DrawLine((int16_t)(x0i+o),(int16_t)y0i,(int16_t)(x1i+o),(int16_t)y1i); }
    }
}
static void menu_fast_arc(float x,float y,float radius,float start,float sweep,float scale,uint32_t c) {
    int count=menu_stroke_count(scale);
    int cx=(int)lroundf(x+offset_x),cy=(int)lroundf(y),base=(int)lroundf(radius);
    int a0=(int)lroundf(start-90.0f),a1=(int)lroundf(start+sweep-90.0f);
    OLED_SetColor(rgb(c),0);
    int first=-(count/2);
    for(int n=0;n<count;n++) {
        int o=first+n;
        int r=base+o;
        if(r<=0) continue;
        if(sweep>=359.5f) OLED_DrawCircle((int16_t)cx,(int16_t)cy,(uint16_t)r);
        else OLED_DrawArc((int16_t)cx,(int16_t)cy,(uint16_t)r,(int16_t)a0,(int16_t)a1);
    }
}
/* One restrained line-symbol family at every carousel depth. Geometry never
 * switches as an item reaches the front; only size and luminance change. */
static void menu_icon_flat(int app,float x,float y,float scale,float depth) {
    float light=0.34f+0.66f*depth;
    uint32_t ink=dim(WHITE,light),accent=dim(app_colors[app],light);
#define L(a,b,d,e) menu_fast_line(x+(a)*scale,y+(b)*scale,x+(d)*scale,y+(e)*scale,scale,ink)
#define A(a,b,r,start,sweep) menu_fast_arc(x+(a)*scale,y+(b)*scale,(r)*scale,start,sweep,scale,ink)
#define C(a,b,d,e) menu_fast_line(x+(a)*scale,y+(b)*scale,x+(d)*scale,y+(e)*scale,scale,accent)
    switch(app) {
    case GL30_TIMER:
        L(-13,-17,13,-17); L(-13,17,13,17);
        L(-10,-17,-10,-10); L(10,-17,10,-10);
        C(-10,-10,10,10); C(10,-10,-10,10);
        L(-10,10,-10,17); L(10,10,10,17); break;
    case GL30_STOPWATCH:
        A(0,2,16,0,360); L(-5,-20,5,-20); L(0,-20,0,-14); L(12,-12,16,-16);
        C(0,2,0,-8); C(0,2,8,6); break;
    case GL30_VOLUME:
        L(-17,-6,-10,-6); L(-17,6,-10,6); L(-17,-6,-17,6);
        L(-10,-6,0,-15); L(0,-15,0,15); L(0,15,-10,6);
        A(0,0,10,54,72); A(0,0,19,47,86); break;
    case GL30_ALARM:
        A(0,1,15,0,360); C(0,1,0,-7); C(0,1,7,4);
        L(-10,13,-14,18); L(10,13,14,18);
        A(-11,-12,7,270,90); A(11,-12,7,0,90); break;
    case GL30_WEATHER:
        A(-5,-6,10,0,360);
        for(int i=0;i<8;i++) C(-5+14*oct_sin[i],-6+14*oct_cos[i],-5+18*oct_sin[i],-6+18*oct_cos[i]);
        L(-10,15,17,15); A(12,7,8,275,230); A(-1,7,9,255,200); break;
    case GL30_FEEL:
        for(int i=0;i<5;i++) { float a=-16.0f+i*8.0f,h=i==2?17.0f:(i%2?11.0f:5.0f); C(a,-h,a,h); }
        break;
    case GL30_SETTINGS:
        A(0,0,13,0,360); A(0,0,5,0,360);
        for(int i=0;i<8;i++) C(13*oct_sin[i],13*oct_cos[i],18*oct_sin[i],18*oct_cos[i]);
        break;
    case GL30_CALENDAR:
        L(-16,-13,16,-13); L(-16,17,16,17); L(-16,-13,-16,17); L(16,-13,16,17);
        L(-16,-5,16,-5); C(-8,-18,-8,-9); C(8,-18,8,-9);
        C(-8,3,-3,3); C(4,3,9,3); C(-8,10,-3,10); C(4,10,9,10); break;
    case GL30_LIGHTING:
        A(0,-4,13,225,270); L(-9,5,-6,12); L(9,5,6,12); C(-6,12,6,12); C(-4,18,4,18); break;
    }
#undef C
#undef A
#undef L
}
static void get_date(const gl30_model *s,struct tm *result) {
    time_t seconds=(time_t)gl30_model_local_seconds(s);
#ifdef _WIN32
    gmtime_s(result,&seconds);
#else
    gmtime_r(&seconds,result);
#endif
}
static void photo(void) {
    OLED_BlitRGB565(offset_x,0,466,466,gl30_summit);
}

/* One sine/cosine pair advances the scale. The bottom sector leaves room for
 * the motor-status text on the glass. */
static void dial_ticks(float start,float sweep,int divisions,int major_every,
                       uint32_t major_color,uint32_t minor_color) {
    float angle=start*0.01745329252f;
    float step=sweep*0.01745329252f/divisions;
    float sine=sinf(angle),cosine=cosf(angle);
    float step_sine=sinf(step),step_cosine=cosf(step);
    int ends=divisions+(sweep<360.0f?1:0);
    for(int i=0;i<ends;i++) {
        if(cosine>=-0.94f) {
            bool major=i%major_every==0;
            float inner=major?211.0f:218.0f;
            line(233+inner*sine,233-inner*cosine,233+223*sine,233-223*cosine,
                 major?2.0f:1.3f,major?major_color:minor_color);
        }
        float next_sine=sine*step_cosine+cosine*step_sine;
        cosine=cosine*step_cosine-sine*step_sine;
        sine=next_sine;
    }
}

static void home(const gl30_model *s) {
    char buf[64];
    photo();
    dial_ticks(0,360,12,3,0x8194a0,0x425663);
    line(233,11,233,24,3,app_colors[GL30_TIMER]);
    if(s->epoch_seconds) {
        struct tm date;
        get_date(s,&date);
        snprintf(buf,sizeof(buf),"%02d:%02d",date.tm_hour,date.tm_min);
        int width=gl30_type_width(GL30_TYPE_WATCH,buf);
        gl30_type_draw(GL30_TYPE_WATCH,(466-width)/2+offset_x,83,buf,rgb(WHITE));
        if(is_zh(s)) {
            static const char *week[]={"日","一","二","三","四","五","六"};
            snprintf(buf,sizeof(buf),"周%s · %02d/%02d",week[date.tm_wday],date.tm_mon+1,date.tm_mday);
        } else {
            static const char *week[]={"SUN","MON","TUE","WED","THU","FRI","SAT"};
            snprintf(buf,sizeof(buf),"%s · %02d/%02d",week[date.tm_wday],date.tm_mon+1,date.tm_mday);
        }
        centered(54,buf,gl30_font_small,0xe3ebef);
    } else {
        const char *placeholder="--:--";
        int width=gl30_type_width(GL30_TYPE_WATCH,placeholder);
        gl30_type_draw(GL30_TYPE_WATCH,(466-width)/2+offset_x,83,placeholder,rgb(WHITE));
        centered(54,tr(s,"CLOCK UNSET","待校时"),gl30_font_small,0xe3ebef);
    }
    if(s->phase==GL30_RUNNING || s->phase==GL30_PAUSED) {
        char t[32]; gl30_format_time(s->remaining_ms,true,t,sizeof(t));
        snprintf(buf,sizeof(buf),"%s · %s",tr(s,"Timer","计时"),t);
        centered(389,buf,gl30_font_small,s->phase==GL30_RUNNING?app_colors[GL30_TIMER]:WHITE);
    }
}
#include "gl30_menu_icons.inc"
#include "gl30_settings_icons.inc"
_Static_assert(sizeof(setting_art)/sizeof(setting_art[0])==GL30_SETTINGS_COUNT,"Settings artwork");

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include <string.h>
/* Sampling many small rows from flash stalls the display's PSRAM copier.
 * Stage the immutable atlas once before starting the UI, never in a frame.
 * This is .bss in external RAM and consumes no internal DMA scratch memory. */
static uint16_t menu_atlas[GL30_MENU_APP_COUNT][sizeof(menu_art[0])/sizeof(uint16_t)]
    EXT_RAM_BSS_ATTR __attribute__((aligned(64)));
static uint16_t setting_atlas[GL30_SETTINGS_COUNT][sizeof(setting_art[0])/sizeof(uint16_t)]
    EXT_RAM_BSS_ATTR __attribute__((aligned(64)));
#else
#define setting_atlas setting_art
#define menu_atlas menu_art
#endif

void gl30_render_prepare_menu(void) {
#ifdef ESP_PLATFORM
    memcpy(menu_atlas,menu_art,sizeof(menu_art));
    memcpy(setting_atlas,setting_art,sizeof(setting_art));
#endif
}

/* One turn is eight Q8 detents. The table includes both quadrant endpoints. */
_Static_assert(GL30_MENU_APP_COUNT==8, "Update the orbit when adding applications");
_Static_assert(sizeof(menu_art)/sizeof(menu_art[0])==GL30_MENU_APP_COUNT, "Missing menu artwork");
static int menu_sine(unsigned phase) {
    unsigned i=phase&1023U;
    int sample=menu_quarter_sine[i>512U?1024U-i:i];
    return (phase&1024U)?-sample:sample;
}

static void scaled_sprite(const uint16_t *pixels,int src,int cx,int cy,int side,unsigned gain) {
    int x=cx-side/2+offset_x,y=cy-side/2;
    if(side==src && gain==32) {
        OLED_BlitRGB565((int16_t)x,(int16_t)y,(uint16_t)side,(uint16_t)side,pixels);
        return;
    }
    /* Reuse one index map for both axes. Only fractional positions need
     * resampling. No heap allocation and no division in the pixel loop. */
    uint8_t map[MENU_SPRITE_MAX];
    uint16_t row[MENU_SPRITE_MAX];
    int step=(src<<16)/side;
    for(int i=0,pos=step/2;i<side;i++,pos+=step) map[i]=(uint8_t)(pos>>16);
    for(int j=0;j<side;j++) {
        const uint16_t *scan=pixels+map[j]*src;
        if(gain==32) {
            for(int i=0;i<side;i++) row[i]=scan[map[i]];
        } else {
            /* Multiply RGB565 channels in parallel, with a five-bit gain. */
            for(int i=0;i<side;i++) {
                uint32_t p=scan[map[i]];
                p=(p|(p<<16))&0x07e0f81fU;
                p=((p*gain)>>5)&0x07e0f81fU;
                row[i]=(uint16_t)(p|(p>>16));
            }
        }
        OLED_BlitRGB565((int16_t)x,(int16_t)(y+j),(uint16_t)side,1,row);
    }
}

static void menu_sprite(int app,int cx,int cy,int side,unsigned gain) {
    if(side<=0 || side>MENU_SPRITE_MAX) return;
    unsigned level=0;
    while(level+1U<sizeof(menu_sizes)/sizeof(menu_sizes[0]) && menu_sizes[level]<side) level++;
    int src=menu_sizes[level];
    const uint16_t *pixels=menu_atlas[app]+menu_offsets[level];
    scaled_sprite(pixels,src,cx,cy,side,gain);
}

static void setting_sprite(int item,int cx,int cy,int side,unsigned gain) {
    if(side<=0 || side>MENU_SPRITE_MAX) return;
    unsigned level=0;
    while(level+1U<sizeof(setting_sizes)/sizeof(setting_sizes[0]) && setting_sizes[level]<side) level++;
    scaled_sprite(setting_atlas[item]+setting_offsets[level],setting_sizes[level],cx,cy,side,gain);
}

static void menu(const gl30_model *s) {
    uint64_t section_us=gl30_platform_time_us();
    render_profile=(gl30_render_profile){0};
    typedef struct { int x,y,d; } placement;
    placement slots[GL30_MENU_APP_COUNT];
    unsigned phase=(unsigned)lroundf(s->menu_visual*256.0f)&2047U;
    for(unsigned i=0;i<GL30_MENU_APP_COUNT;i++) {
        unsigned p=i*256U-phase;
        int sn=menu_sine(p),cs=menu_sine(p+512U);
        int z=(cs+16384)/2; /* 0..1 in Q14 */
        int z2=(z*z+8192)>>14,z4=(z2*z2+8192)>>14;
        int r=25+((11*z+18*((z4*z+8192)>>14)+8192)>>14);
        slots[i]=(placement){233+((166*sn+8192)>>14),216+((141*cs+8192)>>14),2*r};
    }
    render_profile.menu_layout_us=(uint32_t)(gl30_platform_time_us()-section_us);
    section_us=gl30_platform_time_us();
    /* The black corners never cover a neighbour, even mid-detent. */
    for(int i=0;i<GL30_MENU_APP_COUNT;i++)
        menu_sprite(i,slots[i].x,slots[i].y,slots[i].d,32);
    render_profile.menu_icon_us=(uint32_t)(gl30_platform_time_us()-section_us);
    section_us=gl30_platform_time_us();
    centered_fit(181,app_name(s,s->menu_index),gl30_font_title,gl30_font_body,190,WHITE);
    float x=176.0f;
    for(int i=0;i<GL30_MENU_APP_COUNT;i++) {
        if(i==s->menu_index) {
            line(x,244,x+16,244,6,BLUE);
            x+=16;
        } else circle(x,244,3,0x4b5862);
        x+=14;
    }
    render_profile.menu_label_us=(uint32_t)(gl30_platform_time_us()-section_us);
}


static void value_dial(float start,float sweep,int divisions,int major_every,
                       float fraction,uint32_t accent) {
    const float radius=193.0f;
    dial_ticks(start,sweep,divisions,major_every,0x677883,TRACK);
    arc(233,233,radius,start,sweep,2,TRACK);
    float filled=sweep*bound(fraction,0,1);
    if(filled>0.0f) {
        arc(233,233,radius,start,filled,5,accent);
        float angle=(start+filled)*0.01745329252f;
        circle(233+radius*sinf(angle),233-radius*cosf(angle),4.5f,accent);
    }
}
static void timer(const gl30_model *s) {
    char t[32];
    uint32_t remainder=s->remaining_ms%3600000U;
    float turn=s->remaining_ms && !remainder?1.0f:remainder/3600000.0f;
    uint32_t accent=app_colors[GL30_TIMER];
    value_dial(0,360,60,5,turn,s->phase==GL30_PAUSED?dim(accent,0.66f):accent);
    centered(82,tr(s,"TIMER","计时器"),gl30_font_body,MUTED);
    icon(GL30_TIMER,233,158,1.12f,accent);
    gl30_format_time(s->remaining_ms,true,t,sizeof(t));
    centered(202,t,gl30_font_digits,WHITE);
    const char *label=s->phase==GL30_RUNNING?tr(s,"Running","运行中"):
        s->phase==GL30_PAUSED?tr(s,"Paused","暂停"):
        s->phase==GL30_DONE?tr(s,"Done","计时结束"):
        s->remaining_ms?tr(s,"Press to start","单击开始"):tr(s,"Rotate to set","旋转设置");
    centered(300,label,gl30_font_body,s->phase==GL30_DONE?BLUE:s->phase==GL30_RUNNING?accent:MUTED);
}
static void volume(const gl30_model *s) {
    char buf[16];
    uint32_t accent=s->muted?0x627480:BLUE;
    value_dial(225,270,20,5,s->volume/100.0f,accent);
    centered(82,tr(s,"VOLUME","音量"),gl30_font_body,MUTED);
    icon(GL30_VOLUME,233,159,1.36f,accent);
    if(s->muted) line(207,181,260,137,3.5f,WHITE);
    snprintf(buf,sizeof(buf),"%d%%",s->volume);
    centered(202,buf,gl30_font_digits,WHITE);
    centered(300,s->muted?tr(s,"Muted","静音"):tr(s,"Press to mute","单击静音"),
             gl30_font_body,s->muted?WHITE:MUTED);
}
static void stopwatch(const gl30_model *s) {
    char buf[40];
    uint32_t accent=app_colors[GL30_STOPWATCH];
    uint32_t progress=(uint32_t)(s->stopwatch_ms%60000U);
    value_dial(0,360,60,5,progress/60000.0f,accent);
    centered(82,tr(s,"STOPWATCH","秒表"),gl30_font_body,MUTED);
    icon(GL30_STOPWATCH,233,157,1.16f,accent);
    gl30_format_time(s->stopwatch_ms,false,buf,sizeof(buf));
    centered_fit(202,buf,gl30_font_digits,gl30_font_body,370,WHITE);
    int status_y=300;
    if(s->stopwatch_show_centis) {
        snprintf(buf,sizeof(buf),".%02u",(unsigned)(s->stopwatch_ms/10%100));
        centered(276,buf,gl30_font_title,accent);
        status_y=332;
    }
    centered(status_y,s->stopwatch_running?tr(s,"Running","运行中"):
             s->stopwatch_ms?tr(s,"Paused","暂停"):tr(s,"Press to start","单击开始"),
             gl30_font_body,s->stopwatch_running?accent:MUTED);
}
static void lighting(const gl30_model *s) {
    float phase=(s->now_ms%4000)*6.2831853f/4000;
    uint32_t tint=colors[s->light_color];
    uint32_t c=dim(tint,s->light_brightness/100.0f*(s->light_effect==2?0.25f+0.375f*(1-cosf(phase)):1));
    /* Follow the same 3-second lap and trailing quarter as the ring LEDs. */
    float head=s->light_effect==3?(s->now_ms%3000)*0.12f:
               s->light_effect==0?gl30_model_angle(s):0;
    arc(233,118,63,0,360,9,0x202d37);
    if(s->light_effect && s->light_brightness) arc(233,118,63,head-90,s->light_effect==3?90.0f:360.0f,9,c);
    if(s->light_brightness) circle(233+63*sinf(head*0.01745329252f),118-63*cosf(head*0.01745329252f),5,BLUE);
    centered(101,tr(s,"Lighting","灯效"),gl30_font_body,WHITE);
    char brightness[16]; snprintf(brightness,sizeof(brightness),"%d%%",s->light_brightness);
    const char *values[]={effect_name(s,s->light_effect),color_name(s,s->light_color),brightness};
    const char *fields_en[]={"Effect","Color","Level"};
    const char *fields_zh[]={"效果","颜色","亮度"};
    const char **fields=is_zh(s)?fields_zh:fields_en;
    for(int i=0;i<3;i++) {
        int y=230+i*62;
        bool active=i==s->light_field;
        uint32_t ink=active?(s->light_editing?0x76f4c2:BLUE):MUTED;
        if(active) arc(233,233,214,270-(y-233)*0.28f-5,10,4,ink);
        if(i==0) {
            for(int k=-2;k<=2;k++) {
                int h=3+(2-abs(k))*5;
                const float x=(float)(103+6*k);
                line(x,(float)(y-h),x,(float)(y+h),3,ink);
            }
        } else if(i==1) {
            circle(97,(float)y+5,8,0xff8471);
            circle(110,(float)y+5,8,0x56dda4);
            circle(103,(float)y-6,8,0x749cff);
        } else {
            circle(103,(float)y,7,ink);
            for(int k=0;k<8;k++)
                line(103+11*oct_sin[k],y+11*oct_cos[k],103+15*oct_sin[k],y+15*oct_cos[k],2,ink);
        }
        text(136,y-16,fields[i],gl30_font_body,active?WHITE:MUTED);
        int w=gl30_type_width(GL30_TYPE_BODY,values[i]);
        text(360-w,y-16,values[i],gl30_font_body,i==1?tint:ink);
        if(active && s->light_editing) line(360.0f-w,(float)y+23,360,(float)y+23,3,ink);
    }
}
static void alarm_page(const gl30_model *s) {
    uint32_t accent=app_colors[GL30_ALARM];
    uint32_t selected=s->alarm_editing?0x76f4c2:accent;
    int local_minute=gl30_model_alarm_minute(s);
    char hour[16],minute[16];
    snprintf(hour,sizeof(hour),"%02d",local_minute/60);
    snprintf(minute,sizeof(minute),"%02d",local_minute%60);
    centered(52,app_name(s,GL30_ALARM),gl30_font_title,WHITE);
    centered(99,s->epoch_seconds?tr(s,"Beijing time","本地时间"):tr(s,"Clock unset","待校时"),gl30_font_small,MUTED);
    icon(GL30_ALARM,233,158,1.32f,accent);
    const int hour_x=176,minute_x=290;
    centered_at(hour_x,199,hour,gl30_font_digits,s->alarm_field==GL30_ALARM_HOUR?selected:WHITE);
    centered(199,":",gl30_font_digits,MUTED);
    centered_at(minute_x,199,minute,gl30_font_digits,s->alarm_field==GL30_ALARM_MINUTE?selected:WHITE);
    if(s->alarm_field!=GL30_ALARM_SWITCH) {
        const float x=(float)(s->alarm_field==GL30_ALARM_HOUR?hour_x:minute_x);
        line(x-32,276,x+32,276,4,selected);
    }
    const char *status=s->alarm_enabled?tr(s,"Reminder on","提醒开启"):tr(s,"Reminder off","提醒关闭");
    badge(302,status,s->alarm_field==GL30_ALARM_SWITCH?accent:s->alarm_enabled?WHITE:MUTED);
    const char *hint=s->alarm_editing?tr(s,"Rotate · Press to confirm","旋转设置 · 单击确认"):
        s->alarm_field==GL30_ALARM_SWITCH?
        (s->alarm_enabled?tr(s,"Rotate · Press to turn off","旋转选择 · 单击关闭"):
                          tr(s,"Rotate · Press to turn on","旋转选择 · 单击开启")):
        tr(s,"Rotate · Press to edit","旋转选择 · 单击编辑");
    centered(378,hint,gl30_font_small,MUTED);
}
static void alarm_alert(const gl30_model *s) {
    uint32_t accent=app_colors[GL30_ALARM];
    OLED_SetColor(rgb(0x2c1b12),0);
    OLED_DrawBox(offset_x,0,466,466);
    arc(233,233,207,0,360,7,0x89502c);
    circle(233,140,58,0x4b2b18);
    icon(GL30_ALARM,233,140,2.12f,accent);
    centered(207,app_name(s,GL30_ALARM),gl30_font_title,accent);
    int local_minute=gl30_model_alarm_minute(s);
    char value[20];
    snprintf(value,sizeof(value),"%02d:%02d",local_minute/60,local_minute%60);
    centered(250,value,gl30_font_digits,WHITE);
    badge(339,tr(s,"Press to dismiss","按下确认"),accent);
}
static void weather(const gl30_model *s) {
    centered(68,tr(s,"Weather","天气"),gl30_font_title,WHITE);
    icon(GL30_WEATHER,233,156,1.50f,app_colors[GL30_WEATHER]);
    char temperature[16]="--";
    char humidity[32];
    if(s->weather_valid) {
        int value=s->weather_temp_tenths_c;
        if(s->weather_fahrenheit) {
            int scaled=value*9;
            value=(scaled+(scaled<0?-2:2))/5+320;
        }
        int magnitude=abs(value);
        snprintf(temperature,sizeof(temperature),"%s%d.%d",value<0?"-":"",magnitude/10,magnitude%10);
        snprintf(humidity,sizeof(humidity),tr(s,"Humidity %d%%","湿度 %d%%"),s->weather_humidity);
    }
    centered(202,temperature,gl30_font_digits,WHITE);
    centered(275,s->weather_fahrenheit?"°F":"°C",gl30_font_body,MUTED);
    centered(337,s->weather_valid?humidity:tr(s,"No weather data","天气待接入"),gl30_font_body,MUTED);
}
static void calendar(const gl30_model *s) {
    struct tm date; get_date(s,&date); char buf[40];
    centered_fit(30,tr(s,"Calendar","日历"),gl30_font_title,gl30_font_body,300,WHITE);
    if(!s->epoch_seconds) {
        menu_icon_flat(GL30_CALENDAR,233,190,1.7f,1.0f);
        centered_fit(280,tr(s,"Set time","待校时"),gl30_font_title,gl30_font_body,300,MUTED);
        return;
    }

    int year=date.tm_year+1900;
    int month=date.tm_mon;
    static const char *months_en[]={"JAN","FEB","MAR","APR","MAY","JUN","JUL","AUG","SEP","OCT","NOV","DEC"};
    if(is_zh(s)) {
        snprintf(buf,sizeof(buf),"%d年%d月",year,month+1);
        centered_fit(88,buf,gl30_font_body,NULL,280,app_colors[GL30_CALENDAR]);
    } else {
        snprintf(buf,sizeof(buf),"%s %d",months_en[month],year);
        centered_fit(82,buf,gl30_font_title,gl30_font_body,280,app_colors[GL30_CALENDAR]);
    }

    static const char *week_en_sun[]={"S","M","T","W","T","F","S"};
    static const char *week_en_mon[]={"M","T","W","T","F","S","S"};
    static const char *week_zh_sun[]={"日","一","二","三","四","五","六"};
    static const char *week_zh_mon[]={"一","二","三","四","五","六","日"};
    const char **week=is_zh(s)?(s->calendar_monday_first?week_zh_mon:week_zh_sun)
                              :(s->calendar_monday_first?week_en_mon:week_en_sun);
    const int x0=92, dx=47;
    for(int c=0;c<7;c++) centered_at(x0+c*dx,143,week[c],gl30_font_small,MUTED);
    OLED_SetColor(rgb(0x182228),0);
    OLED_DrawLine((int16_t)(82+offset_x),174,(int16_t)(384+offset_x),174);

    int first_wday=(date.tm_wday-((date.tm_mday-1)%7)+7)%7;
    int first_col=s->calendar_monday_first?(first_wday+6)%7:first_wday;
    static const int month_days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    int days=month_days[month];
    bool leap=(year%4==0 && (year%100!=0 || year%400==0));
    if(month==1 && leap) days=29;

    for(int day=1;day<=days;day++) {
        int slot=first_col+day-1;
        int row=slot/7, col=slot%7;
        int y=183+row*39;
        int cx=x0+col*dx;
        if(day==date.tm_mday) {
            uint32_t accent=app_colors[GL30_CALENDAR];
            circle((float)cx,(float)(y+12),16.0f,dim(accent,0.18f));
            arc((float)cx,(float)(y+12),16.0f,0,360,1.5f,accent);
            calendar_day_at(cx,y,day,accent);
        } else {
            calendar_day_at(cx,y,day,0xc5ccd1);
        }
    }
}
/* Five icons follow the left edge. Wrap the integer phase before mapping it
 * onto the arc. The farthest icon vanishes at the seam, even on reversal. */
static void setting_wheel(const gl30_model *s,bool functions,uint32_t accent) {
    int count=functions?GL30_FUNCTION_COUNT:GL30_SETTINGS_COUNT;
    int selected=functions?gl30_setting_app_index(s->settings_function):s->settings_item;
    for(int i=0;i<count;i++) {
        int q=(i-selected)*256+s->settings_slide_q8;
        while(q< -128*count) q+=256*count;
        while(q>  128*count) q-=256*count;
        if(abs(q)>=640) continue;
        float d=q/256.0f,a=fabsf(d),u=d*d;
        int x=83+(int)lroundf(24*u),y=222+(int)lroundf(d*(106-6*u));
        int side=(int)lroundf(a<1?108-46*a:(a<2?82-20*a:84*(2.5f-a)));
        unsigned gain=(unsigned)lroundf(a<2?32-8*a:32*(2.5f-a));
        if(functions) menu_sprite(gl30_setting_app_at(i),x,y,side,gain);
        else setting_sprite(i,x,y,side,gain);
    }
    if(abs(s->settings_slide_q8)<64)
        arc(83,222,59,0,360,2,dim(accent,1.0f-abs(s->settings_slide_q8)/64.0f));
    /* The thin register stays attached to the selected stop, not the icons. */
    for(int i=0;i<count;i++) {
        float mid=90.0f+(i-count/2)*(count==5?14.0f:11.0f);
        float h=(i==selected)?4.7f:2.7f;
        arc(233,233,216,mid-h,2*h,i==selected?5.0f:3.0f,i==selected?accent:0x303943);
    }
}
static void setting_meter(float y,int percent,uint32_t color) {
    float x=211+1.52f*percent;
    line(211,y,363,y,7,TRACK);
    if(percent) line(211,y,x,y,7,color);
    circle(x,y,6,WHITE);
}
static void setting_heading(const gl30_model *s,bool functions,const char *title) {
    const char *group=functions?tr(s,"Functions","功能设置"):tr(s,"Settings","系统设置");
    centered_at(287,110,group,gl30_font_small,MUTED);
    centered_at(287,161,title,gl30_font_title,WHITE);
}
static void settings_root(const gl30_model *s) {
    static const char *labels_en[]={"Display","Lighting","Language","Guide","Functions"};
    static const char *labels_zh[]={"显示","灯效","语言","教程","功能"};
    static const uint32_t accents[]={0xffb45a,0xe2aaff,0x70caff,0x5de5b1,0xbba1ff};
    int item=s->settings_item;
    uint32_t ink=accents[item];
    setting_wheel(s,false,ink);
    setting_heading(s,false,is_zh(s)?labels_zh[item]:labels_en[item]);
    char value[20];
    switch(item) {
    case 0:
        snprintf(value,sizeof(value),"%d%%",s->screen_brightness);
        centered_at(287,216,value,gl30_font_digits,ink);
        setting_meter(315,s->screen_brightness,ink);
        break;
    case 1:
        centered_at(287,231,effect_name(s,s->light_effect),gl30_font_body,colors[s->light_color]);
        for(int i=0;i<6;i++) {
            const float x=(float)(212+30*i);
            circle(x,307,9,colors[i]);
            if(s->light_color==i) arc(x,307,13,0,360,2,WHITE);
        }
        break;
    case 2:
        centered_at(287,230,tr(s,"English","中文"),gl30_font_title,ink);
        line(250,307,275,307,5,is_zh(s)?TRACK:ink);
        line(299,307,324,307,5,is_zh(s)?ink:TRACK);
        break;
    case 3:
        centered_at(287,231,tr(s,"Rotate / press","旋转 / 单击"),gl30_font_body,ink);
        arc(225,308,12,45,268,3,ink);
        line(234,299,234,307,2,ink);
        line(234,299,241,299,2,ink);
        circle(267,308,6,ink);
        circle(301,308,5,ink);
        circle(315,308,5,ink);
        circle(350,308,5,ink);
        arc(350,308,12,0,270,3,ink);
        break;
    case 4:
        centered_at(287,231,tr(s,"7 apps","应用 · 7"),gl30_font_body,ink);
        for(int i=0;i<4;i++) menu_sprite(gl30_setting_app_at(i),215+48*i,310,38,32);
        break;
    }
}
static void settings_display(const gl30_model *s) {
    char b[20]; snprintf(b,sizeof(b),"%d%%",s->screen_brightness);
    value_dial(225,270,20,5,s->screen_brightness/100.0f,0xffb45a);
    setting_sprite(0,233,141,108,32);
    centered(213,b,gl30_font_digits,WHITE);
    centered(310,tr(s,"Brightness","屏幕亮度"),gl30_font_body,0xffb45a);
}
static void settings_language(const gl30_model *s) {
    setting_sprite(2,233,94,108,32);
    centered(163,tr(s,"Language","语言"),gl30_font_title,WHITE);
    for(int i=0;i<2;i++) {
        int y=239+66*i;
        bool selected=i==(int)s->language;
        text(137,y,i?"中文":"English",gl30_font_body,selected?WHITE:MUTED);
        arc(326,(float)y+16,13,0,360,2,selected?0x70caff:TRACK);
        if(selected) circle(326,(float)y+16,8,0x70caff);
    }
    centered(375,tr(s,"Rotate to select","旋转选择"),gl30_font_small,MUTED);
}
static void settings_help(const gl30_model *s) {
    static const char *title_en[]={"Rotate","Press","Double press","Long press"};
    static const char *desc_en[]={"Select / adjust","Confirm / pause","Back","App settings"};
    static const char *title_zh[]={"旋转","单击","双击","长按"};
    static const char *desc_zh[]={"选择 / 调整","确认 / 暂停","返回","当前功能设置"};
    const char **title=is_zh(s)?title_zh:title_en;
    const char **desc=is_zh(s)?desc_zh:desc_en;
    int item=s->settings_item;
    uint32_t ink=0x64e7bc;
    centered(47,tr(s,"Controls","操作教程"),gl30_font_body,MUTED);
    circle(233,172,72,0x092822);
    if(item==0) {
        arc(233,172,48,43,273,5,ink);
        line(268,137,268,155,5,ink);
        line(268,137,285,138,5,ink);
        arc(233,172,29,0,360,3,0x35857b);
        line(233,171,245,157,5,WHITE);
        circle(233,172,4,WHITE);
    } else {
        /* Contact point and feedback rings. The held gesture fills an arc. */
        int n=item==2?2:1;
        for(int i=0;i<n;i++) {
            float x=(float)(233+(i*2+1-n)*29);
            arc(x,172,n==2?24.0f:34.0f,0,360,3,ink);
            circle(x,172,n==2?13.0f:19.0f,WHITE);
        }
        if(item==3) {
            arc(233,172,50,0,360,6,0x214943);
            arc(233,172,50,0,267,6,ink);
        }
    }
    centered(261,title[item],gl30_font_title,WHITE);
    centered(317,desc[item],gl30_font_body,ink);
    for(int i=0;i<4;i++) {
        const float x=(float)(185+i*32);
        if(i==item) line(x-6,387,x+6,387,7,ink);
        else circle(x,387,3.5f,0x45515a);
    }
}
static void settings_function(const gl30_model *s) {
    char value[48]={0}; const char *label=tr(s,"Setting","设置");
    switch(s->settings_function) {
    case GL30_TIMER: label=tr(s,"Step","步进"); snprintf(value,sizeof(value),is_zh(s)?"%d 分钟":"%d min",s->timer_step_minutes); break;
    case GL30_VOLUME: label=tr(s,"Step","步进"); snprintf(value,sizeof(value),"%d%%",s->volume_step_percent); break;
    case GL30_STOPWATCH: label=tr(s,"1/100 s","百分秒"); snprintf(value,sizeof(value),"%s",s->stopwatch_show_centis?tr(s,"On","开启"):tr(s,"Off","关闭")); break;
    case GL30_ALARM: label=tr(s,"Reminder","提醒"); snprintf(value,sizeof(value),"%s",s->alarm_enabled?tr(s,"On","开启"):tr(s,"Off","关闭")); break;
    case GL30_WEATHER: label=tr(s,"Units","单位"); snprintf(value,sizeof(value),"%s",is_zh(s)?(s->weather_fahrenheit?"华氏":"摄氏"):(s->weather_fahrenheit?"°F":"°C")); break;
    case GL30_FEEL: label=tr(s,"Profile","手感"); snprintf(value,sizeof(value),"%s",feel_name(s)); break;
    case GL30_CALENDAR: label=tr(s,"Week","周起始"); snprintf(value,sizeof(value),"%s",s->calendar_monday_first?tr(s,"Monday","周一"):tr(s,"Sunday","周日")); break;
    default: break;
    }
    int app=s->settings_function;
    uint32_t ink=s->settings_editing?0x76f4c2:app_colors[app];
    setting_wheel(s,true,ink);
    setting_heading(s,true,app_name(s,app));
    centered_at(287,218,label,gl30_font_small,MUTED);
    centered_at(287,254,value,gl30_font_title,ink);
    if(s->settings_editing) {
        const float h=(float)(gl30_type_width(GL30_TYPE_TITLE,value)/2+25);
        for(int i=-1;i<=1;i+=2) {
            line(287+i*h,274,287+i*(h-8),265,3,ink);
            line(287+i*h,274,287+i*(h-8),283,3,ink);
        }
    }
    if(app==GL30_STOPWATCH || app==GL30_ALARM) {
        bool on=app==GL30_ALARM?s->alarm_enabled:s->stopwatch_show_centis;
        line(272,330,302,330,29,on?0x26be85:0x3c4851);
        circle(on?302.0f:272.0f,330,11,WHITE);
    } else {
        int steps=app==GL30_VOLUME?s->volume_step_percent:s->timer_step_minutes;
        int count=(app==GL30_WEATHER || app==GL30_CALENDAR)?2:3;
        int pos=app==GL30_WEATHER?s->weather_fahrenheit:
                app==GL30_CALENDAR?s->calendar_monday_first:
                app==GL30_FEEL?s->feel_profile:(steps==1?0:steps==5?1:2);
        for(int i=0;i<count;i++) {
            float x=(float)(287+46*i-23*(count-1));
            line(x-16,330,x+16,330,6,pos==i?ink:TRACK);
        }
    }
}
static void settings(const gl30_model *s) {
    if(s->settings_page==GL30_SETTINGS_ROOT) settings_root(s);
    else if(s->settings_page==GL30_SETTINGS_DISPLAY) settings_display(s);
    else if(s->settings_page==GL30_SETTINGS_LIGHT) lighting(s);
    else if(s->settings_page==GL30_SETTINGS_LANGUAGE) settings_language(s);
    else if(s->settings_page==GL30_SETTINGS_HELP) settings_help(s);
    else settings_function(s);
}
static void feel(const gl30_model *s) {
    uint32_t accent=app_colors[GL30_FEEL];
    centered_fit(58,app_name(s,GL30_FEEL),gl30_font_title,gl30_font_body,330,WHITE);
    arc(233,235,198,0,360,2,0x172127);
    circle(233,174,58,dim(accent,0.08f));
    menu_icon_flat(GL30_FEEL,233,174,2.05f,1.0f);
    centered_fit(262,feel_name(s),gl30_font_title,gl30_font_body,300,accent);
    for(int i=0;i<3;i++) {
        float x=233.0f+(float)(i-1)*46.0f;
        line(x-16,324,x+16,324,6,s->feel_profile==i?accent:TRACK);
    }
    centered(356,tr(s,"Rotate to select","旋转选择"),gl30_font_small,MUTED);
}
void gl30_draw_scene(const gl30_model *s,int16_t x_offset,int16_t clip_x,uint16_t clip_width) {
    offset_x=x_offset;
    OLED_SetClipWindow(clip_x,0,clip_width,OLED_GetHeight());
    OLED_SetColor(rgb(WHITE),0); OLED_SetDrawMode(OLED_DRAW_SET);
    OLED_SetBackgroundMode(OLED_BG_TRANSPARENT);
    if(s->off) return;
    if(s->alarm_ringing) {
        alarm_alert(s);
        OLED_SetColor(rgb(WHITE),0);
        return;
    }
    if(s->page==GL30_HOME) home(s);
    else if(s->page==GL30_MENU) menu(s);
    else switch(s->app) {
    case GL30_TIMER: timer(s); break;
    case GL30_VOLUME: volume(s); break;
    case GL30_STOPWATCH: stopwatch(s); break;
    case GL30_ALARM: alarm_page(s); break;
    case GL30_WEATHER: weather(s); break;
    case GL30_FEEL: feel(s); break;
    case GL30_SETTINGS: settings(s); break;
    case GL30_CALENDAR: calendar(s); break;
    case GL30_LIGHTING: lighting(s); break;
    }
    if(s->endstop) badge(383,s->endstop<0?tr(s,"Minimum","已到下限"):tr(s,"Maximum","已到上限"),BLUE);
    if(s->fault) badge(383,"FAULT",0xff677b);
    /* Cached menu chrome is already blended into this physical buffer. */
    if(s->page!=GL30_MENU || menu_render_mode==0U) motor_status(s);
    if(s->touch_feedback) {
        arc(s->touch_feedback_x,s->touch_feedback_y,14,0,360,3,BLUE);
        circle(s->touch_feedback_x,s->touch_feedback_y,3,WHITE);
    }
    OLED_SetColor(rgb(WHITE),0);
}
