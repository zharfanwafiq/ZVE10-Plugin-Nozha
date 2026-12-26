#include "zvp_ui_internal.h"
#include "zvp_aspect.h"

typedef struct zvp_aspect_wb_ctx {
    lv_obj_t *back_win;
    lv_obj_t *btn_back;
    lv_obj_t *lbl_back;

    lv_obj_t *dock_win;
    lv_obj_t *preset_btns[ZVP_ASPECT_PRESET_COUNT];
    lv_obj_t *preset_lbls[ZVP_ASPECT_PRESET_COUNT];
    lv_obj_t *btn_enable;
    lv_obj_t *lbl_enable;
    lv_obj_t *btn_style;
    lv_obj_t *lbl_style;
    lv_obj_t *btn_guide;
    lv_obj_t *lbl_guide;
    lv_obj_t *btn_par;
    lv_obj_t *lbl_par;
    lv_obj_t *btn_done;

    bool   visible;
    void (*on_exit)(zvp_ui_t *ui);
} zvp_aspect_wb_ctx_t;

#define ZVP_ASPECT_MAX_RECT_LINES 8
#define ZVP_ASPECT_MAX_VEC_LINES  3
#define ZVP_ASPECT_MAX_VEC_PTS    40

typedef struct zvp_aspect_ov_ctx {
    lv_obj_t *aspect_layer;
    lv_obj_t *aspect_bars[4];
    lv_obj_t *aspect_frame_box;
    lv_obj_t *aspect_safe_box;
    lv_obj_t *aspect_lines[ZVP_ASPECT_MAX_RECT_LINES];
    lv_obj_t *aspect_vec[ZVP_ASPECT_MAX_VEC_LINES];
    lv_point_precise_t vec_pts[ZVP_ASPECT_MAX_VEC_LINES][ZVP_ASPECT_MAX_VEC_PTS];
} zvp_aspect_ov_ctx_t;

static zvp_aspect_wb_ctx_t s_asp;
static zvp_aspect_ov_ctx_t s_asp_ov;

static void trigger_aspect_toggle(zvp_runtime_t *rt, const char *src)
{
    if (!rt) return;
    zvp_aspect_set_enabled(&rt->aspect, !rt->aspect.enabled);
    zvp_aspect_recompute(&rt->aspect, zvp_input_is_ui_rotated_180(&rt->input));
    zvp_runtime_save_prefs();
    zvp_logf("[aspect] toggle(%s) -> en=%d preset=%s",
             src ? src : "?", rt->aspect.enabled ? 1 : 0,
             zvp_aspect_get_current_preset(&rt->aspect)->label);
    zvp_ui_refresh(&rt->ui);
}

static void trigger_aspect_select_preset(zvp_runtime_t *rt, uint8_t idx, const char *src)
{
    if (!rt || idx >= ZVP_ASPECT_PRESET_COUNT) return;
    if (!rt->aspect.enabled) {
        zvp_aspect_set_enabled(&rt->aspect, true);
    }
    zvp_aspect_select_preset(&rt->aspect, idx);
    zvp_aspect_recompute(&rt->aspect, zvp_input_is_ui_rotated_180(&rt->input));
    zvp_runtime_save_prefs();
    zvp_logf("[aspect] preset(%s) -> %s", src ? src : "?",
             zvp_aspect_get_current_preset(&rt->aspect)->label);
    zvp_ui_refresh(&rt->ui);
}

static void trigger_aspect_style_cycle(zvp_runtime_t *rt, int step, const char *src)
{
    if (!rt) return;
    zvp_aspect_cycle_style(&rt->aspect, step);
    zvp_runtime_save_prefs();
    zvp_logf("[aspect] style(%s) -> %s", src ? src : "?",
             zvp_aspect_style_name(rt->aspect.style));
    zvp_ui_refresh(&rt->ui);
}

static void trigger_aspect_guide_cycle(zvp_runtime_t *rt, int step, const char *src)
{
    if (!rt) return;
    zvp_aspect_cycle_guide(&rt->aspect, step);
    zvp_runtime_save_prefs();
    zvp_logf("[aspect] guide(%s) -> %s", src ? src : "?",
             zvp_aspect_guide_name(rt->aspect.guide));
    zvp_ui_refresh(&rt->ui);
}

static void trigger_aspect_par_cycle(zvp_runtime_t *rt, int step, const char *src)
{
    if (!rt) return;
    zvp_aspect_cycle_par_mode(&rt->aspect, step);
    zvp_aspect_recompute(&rt->aspect, zvp_input_is_ui_rotated_180(&rt->input));
    zvp_runtime_save_prefs();
    zvp_logf("[aspect] par(%s) -> %s", src ? src : "?",
             zvp_aspect_par_mode_name(rt->aspect.par_mode));
    zvp_ui_refresh(&rt->ui);
}

/* ============================================================================
 * 全屏构图遮罩与三分线底层叠加（不拦截触控，零冗余重绘）
 * ========================================================================== */

static lv_obj_t *make_aspect_overlay_rect(lv_obj_t *parent, lv_color_t color, uint8_t bg_opa)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_style_bg_color(obj, color, 0);
    lv_obj_set_style_bg_opa(obj, bg_opa, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_radius(obj, 0, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    return obj;
}

static void apply_overlay_bar(lv_obj_t *bar, const zvp_aspect_rect_t *r, uint8_t opa)
{
    if (!bar) return;
    if (!r || r->w <= 0 || r->h <= 0 || opa == 0u) {
        lv_obj_add_flag(bar, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_set_pos(bar, r->x, r->y);
    lv_obj_set_size(bar, r->w, r->h);
    lv_obj_set_style_bg_opa(bar, opa, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_HIDDEN);
}

static void apply_overlay_line(lv_obj_t *line, int16_t x, int16_t y, int16_t w, int16_t h, bool show)
{
    if (!line) return;
    if (!show || w <= 0 || h <= 0) {
        lv_obj_add_flag(line, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_set_pos(line, x, y);
    lv_obj_set_size(line, w, h);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *make_aspect_overlay_vec(lv_obj_t *parent, lv_color_t color, uint8_t opa)
{
    lv_obj_t *ln = lv_line_create(parent);
    lv_obj_remove_style_all(ln);
    lv_obj_set_pos(ln, 0, 0);
    lv_obj_set_size(ln, ZVP_SCREEN_WIDTH, ZVP_SCREEN_HEIGHT);
    lv_obj_set_style_line_color(ln, color, 0);
    lv_obj_set_style_line_width(ln, 1, 0);
    lv_obj_set_style_line_opa(ln, opa, 0);
    lv_obj_set_style_line_rounded(ln, true, 0);
    lv_obj_clear_flag(ln, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(ln, LV_OBJ_FLAG_HIDDEN);
    return ln;
}

static void apply_overlay_vec(int slot, uint32_t pt_count, bool show)
{
    if (slot < 0 || slot >= ZVP_ASPECT_MAX_VEC_LINES || !s_asp_ov.aspect_vec[slot]) return;
    if (!show || pt_count < 2u || pt_count > ZVP_ASPECT_MAX_VEC_PTS) {
        lv_obj_add_flag(s_asp_ov.aspect_vec[slot], LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_line_set_points(s_asp_ov.aspect_vec[slot], s_asp_ov.vec_pts[slot], pt_count);
    lv_obj_clear_flag(s_asp_ov.aspect_vec[slot], LV_OBJ_FLAG_HIDDEN);
}

/* 纯整数 6 段四分之一椭圆逼近斐波那契黄金螺旋（零浮点、零 libm 依赖） */
static uint32_t build_golden_spiral_pts(lv_point_precise_t *out, uint32_t cap,
                                        int16_t fx, int16_t fy, int16_t fw, int16_t fh,
                                        bool mirror_180)
{
    /* 0°, 15°, 30°, 45°, 60°, 75°, 90° 的 cos*1000 与 sin*1000 */
    static const int32_t k_cos[7] = { 1000, 966, 866, 707, 500, 259, 0 };
    static const int32_t k_sin[7] = { 0, 259, 500, 707, 866, 966, 1000 };

    int32_t rx = fx, ry = fy, rw = fw, rh = fh;
    uint32_t cnt = 0u;

    for (int step = 0; step < 6; ++step) {
        if (rw < 4 || rh < 4) break;
        int32_t dir = step & 3;
        int32_t cx = 0, cy = 0, a = 0, b = 0;

        if (dir == 0) {
            /* 左切大块 (61.8% 宽)，弧从左下 -> 右上，圆心在右下 */
            a = (rw * 618) / 1000;
            if (a < 2) a = 2;
            b = rh;
            cx = rx + a;
            cy = ry + rh;
            rx += a;
            rw -= a;
        } else if (dir == 1) {
            /* 上切大块 (61.8% 高)，弧从左上 -> 右下，圆心在左下 */
            a = rw;
            b = (rh * 618) / 1000;
            if (b < 2) b = 2;
            cx = rx;
            cy = ry + b;
            ry += b;
            rh -= b;
        } else if (dir == 2) {
            /* 右切大块 (61.8% 宽)，弧从右上 -> 左下，圆心在左上 */
            a = (rw * 618) / 1000;
            if (a < 2) a = 2;
            b = rh;
            cx = rx + rw - a;
            cy = ry;
            rw -= a;
        } else {
            /* 下切大块 (61.8% 高)，弧从右下 -> 左上，圆心在右上 */
            a = rw;
            b = (rh * 618) / 1000;
            if (b < 2) b = 2;
            cx = rx + rw;
            cy = ry + rh - b;
            rh -= b;
        }

        int k_start = (step == 0) ? 0 : 1;
        for (int k = k_start; k < 7 && cnt < cap; ++k) {
            int32_t px = cx, py = cy;
            if (dir == 0) {
                px = cx - (a * k_cos[k]) / 1000;
                py = cy - (b * k_sin[k]) / 1000;
            } else if (dir == 1) {
                px = cx + (a * k_sin[k]) / 1000;
                py = cy - (b * k_cos[k]) / 1000;
            } else if (dir == 2) {
                px = cx + (a * k_cos[k]) / 1000;
                py = cy + (b * k_sin[k]) / 1000;
            } else {
                px = cx - (a * k_sin[k]) / 1000;
                py = cy + (b * k_cos[k]) / 1000;
            }
            if (mirror_180) {
                px = (int32_t)fx + (int32_t)fw - (px - (int32_t)fx);
                py = (int32_t)fy + (int32_t)fh - (py - (int32_t)fy);
            }
            out[cnt].x = (lv_value_precise_t)px;
            out[cnt].y = (lv_value_precise_t)py;
            cnt++;
        }
    }
    return cnt;
}

static void aspect_overlay_build_internal(lv_obj_t *scr)
{
    memset(&s_asp_ov, 0, sizeof(s_asp_ov));

    s_asp_ov.aspect_layer = lv_obj_create(scr);
    lv_obj_remove_style_all(s_asp_ov.aspect_layer);
    lv_obj_set_pos(s_asp_ov.aspect_layer, 0, 0);
    lv_obj_set_size(s_asp_ov.aspect_layer, ZVP_SCREEN_WIDTH, ZVP_SCREEN_HEIGHT);
    lv_obj_set_style_bg_opa(s_asp_ov.aspect_layer, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(s_asp_ov.aspect_layer, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < 4; ++i) {
        s_asp_ov.aspect_bars[i] = make_aspect_overlay_rect(s_asp_ov.aspect_layer, ZVP_COLOR_BG_BLACK, 119);
    }

    s_asp_ov.aspect_frame_box = lv_obj_create(s_asp_ov.aspect_layer);
    lv_obj_remove_style_all(s_asp_ov.aspect_frame_box);
    lv_obj_set_style_bg_opa(s_asp_ov.aspect_frame_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(s_asp_ov.aspect_frame_box, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_border_width(s_asp_ov.aspect_frame_box, 1, 0);
    lv_obj_set_style_border_opa(s_asp_ov.aspect_frame_box, 187, 0);
    lv_obj_set_style_radius(s_asp_ov.aspect_frame_box, 0, 0);
    lv_obj_clear_flag(s_asp_ov.aspect_frame_box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_asp_ov.aspect_frame_box, LV_OBJ_FLAG_HIDDEN);

    s_asp_ov.aspect_safe_box = lv_obj_create(s_asp_ov.aspect_layer);
    lv_obj_remove_style_all(s_asp_ov.aspect_safe_box);
    lv_obj_set_style_bg_opa(s_asp_ov.aspect_safe_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(s_asp_ov.aspect_safe_box, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_border_width(s_asp_ov.aspect_safe_box, 1, 0);
    lv_obj_set_style_border_opa(s_asp_ov.aspect_safe_box, 136, 0);
    lv_obj_set_style_radius(s_asp_ov.aspect_safe_box, 0, 0);
    lv_obj_clear_flag(s_asp_ov.aspect_safe_box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_asp_ov.aspect_safe_box, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < ZVP_ASPECT_MAX_RECT_LINES; ++i) {
        s_asp_ov.aspect_lines[i] = make_aspect_overlay_rect(s_asp_ov.aspect_layer, ZVP_COLOR_WHITE, 119);
    }
    for (int i = 0; i < ZVP_ASPECT_MAX_VEC_LINES; ++i) {
        s_asp_ov.aspect_vec[i] = make_aspect_overlay_vec(s_asp_ov.aspect_layer, ZVP_COLOR_WHITE, 136);
    }

    lv_obj_add_flag(s_asp_ov.aspect_layer, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_background(s_asp_ov.aspect_layer);
}

void zvp_ui_aspect_sync_overlay(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    if (!ui || !ui->built || !s_asp_ov.aspect_layer || !rt) {
        return;
    }

    static bool s_prev_show = false;
    static zvp_aspect_layout_t s_prev_layout;
    static zvp_aspect_style_t s_prev_style = ZVP_ASPECT_STYLE_COUNT;
    static zvp_aspect_guide_t s_prev_guide = ZVP_ASPECT_GUIDE_COUNT;

    bool show_aspect = zvp_aspect_should_display(&rt->aspect,
                                                 (!s_asp.visible && rt->input.menu_visible) ||
                                                 rt->input.lut_drawer_open);

    if (!show_aspect || !rt->aspect.layout.valid) {
        if (s_prev_show) {
            s_prev_show = false;
            lv_obj_add_flag(s_asp_ov.aspect_layer, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }

    const zvp_aspect_layout_t *ly = &rt->aspect.layout;
    bool unchanged = s_prev_show &&
                     s_prev_style == rt->aspect.style &&
                     s_prev_guide == rt->aspect.guide &&
                     memcmp(&s_prev_layout, ly, sizeof(*ly)) == 0;
    if (unchanged) {
        return;
    }

    s_prev_show = true;
    s_prev_style = rt->aspect.style;
    s_prev_guide = rt->aspect.guide;
    s_prev_layout = *ly;

    uint8_t mask_opa = zvp_aspect_style_opa(rt->aspect.style);
    for (int i = 0; i < 4; ++i) {
        const zvp_aspect_rect_t *r = (i == 0) ? &ly->bar_top
                                   : (i == 1) ? &ly->bar_bottom
                                   : (i == 2) ? &ly->bar_left
                                              : &ly->bar_right;
        apply_overlay_bar(s_asp_ov.aspect_bars[i], r, mask_opa);
    }

    if (rt->aspect.guide != ZVP_ASPECT_GUIDE_NONE &&
        ly->frame_rect.w > 2 && ly->frame_rect.h > 2) {
        int32_t bw = (rt->aspect.style == ZVP_ASPECT_STYLE_FRAME_ONLY) ? 2 : 1;
        uint8_t b_opa = (rt->aspect.style == ZVP_ASPECT_STYLE_FRAME_ONLY) ? 238u : 187u;
        lv_obj_set_pos(s_asp_ov.aspect_frame_box, ly->frame_rect.x, ly->frame_rect.y);
        lv_obj_set_size(s_asp_ov.aspect_frame_box, ly->frame_rect.w, ly->frame_rect.h);
        lv_obj_set_style_border_width(s_asp_ov.aspect_frame_box, bw, 0);
        lv_obj_set_style_border_opa(s_asp_ov.aspect_frame_box, b_opa, 0);
        lv_obj_clear_flag(s_asp_ov.aspect_frame_box, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_asp_ov.aspect_frame_box, LV_OBJ_FLAG_HIDDEN);
    }

    /* 先隐藏全部辅助构图线，再按当前模式精确绘制 */
    for (int i = 0; i < ZVP_ASPECT_MAX_RECT_LINES; ++i) {
        apply_overlay_line(s_asp_ov.aspect_lines[i], 0, 0, 0, 0, false);
    }
    for (int i = 0; i < ZVP_ASPECT_MAX_VEC_LINES; ++i) {
        apply_overlay_vec(i, 0u, false);
    }
    if (s_asp_ov.aspect_safe_box) {
        lv_obj_add_flag(s_asp_ov.aspect_safe_box, LV_OBJ_FLAG_HIDDEN);
    }

    int16_t fx = ly->frame_rect.x;
    int16_t fy = ly->frame_rect.y;
    int16_t fw = ly->frame_rect.w;
    int16_t fh = ly->frame_rect.h;
    bool valid_box = (fw >= 30) && (fh >= 30);

    if (valid_box) {
        switch (rt->aspect.guide) {
        case ZVP_ASPECT_GUIDE_THIRDS:
            apply_overlay_line(s_asp_ov.aspect_lines[0], (int16_t)(fx + fw / 3), fy, 1, fh, true);
            apply_overlay_line(s_asp_ov.aspect_lines[1], (int16_t)(fx + (fw * 2) / 3), fy, 1, fh, true);
            apply_overlay_line(s_asp_ov.aspect_lines[2], fx, (int16_t)(fy + fh / 3), fw, 1, true);
            apply_overlay_line(s_asp_ov.aspect_lines[3], fx, (int16_t)(fy + (fh * 2) / 3), fw, 1, true);
            break;

        case ZVP_ASPECT_GUIDE_PHI:
            apply_overlay_line(s_asp_ov.aspect_lines[0], (int16_t)(fx + (fw * 382) / 1000), fy, 1, fh, true);
            apply_overlay_line(s_asp_ov.aspect_lines[1], (int16_t)(fx + (fw * 618) / 1000), fy, 1, fh, true);
            apply_overlay_line(s_asp_ov.aspect_lines[2], fx, (int16_t)(fy + (fh * 382) / 1000), fw, 1, true);
            apply_overlay_line(s_asp_ov.aspect_lines[3], fx, (int16_t)(fy + (fh * 618) / 1000), fw, 1, true);
            break;

        case ZVP_ASPECT_GUIDE_GRID_4X4:
            for (int k = 1; k <= 3; ++k) {
                apply_overlay_line(s_asp_ov.aspect_lines[k - 1], (int16_t)(fx + (fw * k) / 4), fy, 1, fh, true);
                apply_overlay_line(s_asp_ov.aspect_lines[3 + k - 1], fx, (int16_t)(fy + (fh * k) / 4), fw, 1, true);
            }
            break;

        case ZVP_ASPECT_GUIDE_GRID_6X4:
            for (int k = 1; k <= 5; ++k) {
                apply_overlay_line(s_asp_ov.aspect_lines[k - 1], (int16_t)(fx + (fw * k) / 6), fy, 1, fh, true);
            }
            for (int k = 1; k <= 3; ++k) {
                apply_overlay_line(s_asp_ov.aspect_lines[5 + k - 1], fx, (int16_t)(fy + (fh * k) / 4), fw, 1, true);
            }
            break;

        case ZVP_ASPECT_GUIDE_CENTER: {
            int16_t cx = (int16_t)(fx + fw / 2);
            int16_t cy = (int16_t)(fy + fh / 2);
            apply_overlay_line(s_asp_ov.aspect_lines[0], cx, fy, 1, fh, true);
            apply_overlay_line(s_asp_ov.aspect_lines[1], fx, cy, fw, 1, true);
            /* 中心加粗十字准星 */
            apply_overlay_line(s_asp_ov.aspect_lines[2], (int16_t)(cx - 12), (int16_t)(cy - 1), 25, 3, true);
            apply_overlay_line(s_asp_ov.aspect_lines[3], (int16_t)(cx - 1), (int16_t)(cy - 12), 3, 25, true);
            break;
        }

        case ZVP_ASPECT_GUIDE_DIAGONAL:
            s_asp_ov.vec_pts[0][0].x = fx;      s_asp_ov.vec_pts[0][0].y = fy;
            s_asp_ov.vec_pts[0][1].x = fx + fw; s_asp_ov.vec_pts[0][1].y = fy + fh;
            apply_overlay_vec(0, 2u, true);
            s_asp_ov.vec_pts[1][0].x = fx + fw; s_asp_ov.vec_pts[1][0].y = fy;
            s_asp_ov.vec_pts[1][1].x = fx;      s_asp_ov.vec_pts[1][1].y = fy + fh;
            apply_overlay_vec(1, 2u, true);
            break;

        case ZVP_ASPECT_GUIDE_TRIANGLES_L:
        case ZVP_ASPECT_GUIDE_TRIANGLES_R: {
            int64_t w2 = (int64_t)fw * (int64_t)fw;
            int64_t h2 = (int64_t)fh * (int64_t)fh;
            int64_t denom = w2 + h2;
            if (denom > 0) {
                int16_t px1 = (int16_t)((w2 * fw) / denom);
                int16_t py1 = (int16_t)((w2 * fh) / denom);
                int16_t px2 = (int16_t)((h2 * fw) / denom);
                int16_t py2 = (int16_t)((h2 * fh) / denom);
                if (rt->aspect.guide == ZVP_ASPECT_GUIDE_TRIANGLES_L) {
                    s_asp_ov.vec_pts[0][0].x = fx;           s_asp_ov.vec_pts[0][0].y = fy;
                    s_asp_ov.vec_pts[0][1].x = fx + fw;      s_asp_ov.vec_pts[0][1].y = fy + fh;
                    s_asp_ov.vec_pts[1][0].x = fx + fw;      s_asp_ov.vec_pts[1][0].y = fy;
                    s_asp_ov.vec_pts[1][1].x = fx + px1;     s_asp_ov.vec_pts[1][1].y = fy + py1;
                    s_asp_ov.vec_pts[2][0].x = fx;           s_asp_ov.vec_pts[2][0].y = fy + fh;
                    s_asp_ov.vec_pts[2][1].x = fx + px2;     s_asp_ov.vec_pts[2][1].y = fy + py2;
                } else {
                    s_asp_ov.vec_pts[0][0].x = fx;           s_asp_ov.vec_pts[0][0].y = fy + fh;
                    s_asp_ov.vec_pts[0][1].x = fx + fw;      s_asp_ov.vec_pts[0][1].y = fy;
                    s_asp_ov.vec_pts[1][0].x = fx;           s_asp_ov.vec_pts[1][0].y = fy;
                    s_asp_ov.vec_pts[1][1].x = fx + fw - px1; s_asp_ov.vec_pts[1][1].y = fy + py1;
                    s_asp_ov.vec_pts[2][0].x = fx + fw;      s_asp_ov.vec_pts[2][0].y = fy + fh;
                    s_asp_ov.vec_pts[2][1].x = fx + fw - px2; s_asp_ov.vec_pts[2][1].y = fy + py2;
                }
                apply_overlay_vec(0, 2u, true);
                apply_overlay_vec(1, 2u, true);
                apply_overlay_vec(2, 2u, true);
            }
            break;
        }

        case ZVP_ASPECT_GUIDE_DIAMOND: {
            int16_t cx = (int16_t)(fx + fw / 2);
            int16_t cy = (int16_t)(fy + fh / 2);
            s_asp_ov.vec_pts[0][0].x = cx;      s_asp_ov.vec_pts[0][0].y = fy;
            s_asp_ov.vec_pts[0][1].x = fx + fw; s_asp_ov.vec_pts[0][1].y = cy;
            s_asp_ov.vec_pts[0][2].x = cx;      s_asp_ov.vec_pts[0][2].y = fy + fh;
            s_asp_ov.vec_pts[0][3].x = fx;      s_asp_ov.vec_pts[0][3].y = cy;
            s_asp_ov.vec_pts[0][4].x = cx;      s_asp_ov.vec_pts[0][4].y = fy;
            apply_overlay_vec(0, 5u, true);
            break;
        }

        case ZVP_ASPECT_GUIDE_SPIRAL_TL:
        case ZVP_ASPECT_GUIDE_SPIRAL_BR: {
            bool mir = (rt->aspect.guide == ZVP_ASPECT_GUIDE_SPIRAL_BR);
            uint32_t npts = build_golden_spiral_pts(s_asp_ov.vec_pts[0], ZVP_ASPECT_MAX_VEC_PTS,
                                                    fx, fy, fw, fh, mir);
            apply_overlay_vec(0, npts, true);
            break;
        }

        case ZVP_ASPECT_GUIDE_SAFE_90: {
            int16_t mx = (int16_t)(fw / 20);
            int16_t my = (int16_t)(fh / 20);
            int16_t sw = (int16_t)(fw - mx * 2);
            int16_t sh = (int16_t)(fh - my * 2);
            if (s_asp_ov.aspect_safe_box && sw > 4 && sh > 4) {
                lv_obj_set_pos(s_asp_ov.aspect_safe_box, (int16_t)(fx + mx), (int16_t)(fy + my));
                lv_obj_set_size(s_asp_ov.aspect_safe_box, sw, sh);
                lv_obj_clear_flag(s_asp_ov.aspect_safe_box, LV_OBJ_FLAG_HIDDEN);
            }
            int16_t cx = (int16_t)(fx + fw / 2);
            int16_t cy = (int16_t)(fy + fh / 2);
            apply_overlay_line(s_asp_ov.aspect_lines[0], (int16_t)(cx - 10), cy, 21, 1, true);
            apply_overlay_line(s_asp_ov.aspect_lines[1], cx, (int16_t)(cy - 10), 1, 21, true);
            break;
        }

        case ZVP_ASPECT_GUIDE_NONE:
        case ZVP_ASPECT_GUIDE_BORDER:
        default:
            break;
        }
    }

    lv_obj_clear_flag(s_asp_ov.aspect_layer, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_background(s_asp_ov.aspect_layer);
}

/* ============================================================================
 * 透明实时选框工作台 (aspect_live): 左上极轻返回 + 底部 126px B1 控制台
 * ========================================================================== */

static void on_wb_exit_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (rt && s_asp.on_exit) {
        s_asp.on_exit(&rt->ui);
    }
}

static void on_wb_preset_clicked(lv_event_t *e)
{
    uint8_t idx = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_asp.preset_btns[idx]);
    trigger_aspect_select_preset(rt, idx, "wb_preset");
}

static void on_wb_enable_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_asp.btn_enable);
    trigger_aspect_toggle(rt, "wb_enable");
}

static void on_wb_style_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_asp.btn_style);
    trigger_aspect_style_cycle(rt, 1, "wb_style");
}

static void on_wb_guide_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_asp.btn_guide);
    trigger_aspect_guide_cycle(rt, 1, "wb_guide");
}

static void on_wb_par_clicked(lv_event_t *e)
{
    (void)e;
    zvp_runtime_t *rt = zvp_runtime_get();
    if (!rt) return;
    zvp_ui_set_focus_obj(&rt->ui, s_asp.btn_par);
    trigger_aspect_par_cycle(rt, 1, "wb_par");
}

static lv_obj_t *make_b1_dock_btn(lv_obj_t *parent, int32_t x, int32_t y,
                                  int32_t w, int32_t h, const char *txt,
                                  lv_event_cb_t cb, void *ud, lv_obj_t **out_lbl)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    zvp_ui_style_frameless_item(btn);
    lv_obj_set_style_bg_color(btn, ZVP_COLOR_WHITE, 0);
    lv_obj_set_style_bg_opa(btn, ZVP_UI_OPA_B1_ACT_TINT, 0);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, ud);

    lv_obj_t *lbl = zvp_ui_make_label(btn, txt, &zvp_font_zh18, ZVP_COLOR_WHITE);
    lv_obj_set_width(lbl, w - 6);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(lbl);
    if (out_lbl) *out_lbl = lbl;
    return btn;
}

void zvp_ui_aspect_workbench_build(zvp_ui_t *ui, lv_obj_t *scr,
                                   void (*on_exit)(zvp_ui_t *ui))
{
    (void)ui;
    memset(&s_asp, 0, sizeof(s_asp));
    s_asp.on_exit = on_exit;

    aspect_overlay_build_internal(scr);

    /* 左上极轻 B1 返回键 (0, 0, 188x56, opa=68) */
    s_asp.back_win = lv_obj_create(scr);
    lv_obj_set_pos(s_asp.back_win, 0, 0);
    lv_obj_set_size(s_asp.back_win, 188, 56);
    lv_obj_set_style_bg_color(s_asp.back_win, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(s_asp.back_win, ZVP_UI_OPA_B1_LIGHT, 0);
    lv_obj_set_style_border_width(s_asp.back_win, 0, 0);
    lv_obj_set_style_radius(s_asp.back_win, 0, 0);
    lv_obj_set_style_pad_all(s_asp.back_win, 0, 0);
    lv_obj_clear_flag(s_asp.back_win, LV_OBJ_FLAG_SCROLLABLE);

    (void)zvp_ui_make_divider(s_asp.back_win, 187, 0, 1, 56, ZVP_UI_OPA_B1_DIVIDER);
    (void)zvp_ui_make_divider(s_asp.back_win, 0, 55, 188, 1, ZVP_UI_OPA_B1_DIVIDER);

    s_asp.btn_back = lv_button_create(s_asp.back_win);
    lv_obj_set_pos(s_asp.btn_back, 0, 0);
    lv_obj_set_size(s_asp.btn_back, 187, 55);
    zvp_ui_style_frameless_item(s_asp.btn_back);
    lv_obj_add_event_cb(s_asp.btn_back, on_wb_exit_clicked, LV_EVENT_CLICKED, NULL);
    s_asp.lbl_back = zvp_ui_make_label(s_asp.btn_back, ZVP_TR("< 构图", "< Aspect", "< Khung", "< 構図", "< สัดส่วน", "< Rasio", "< 構圖"),
                                       &zvp_font_zh20, ZVP_COLOR_WHITE);
    lv_obj_center(s_asp.lbl_back);
    lv_obj_add_flag(s_asp.back_win, LV_OBJ_FLAG_HIDDEN);

    /* 底部 B1 控制坞 (0, 284, 640x144, opa=119, 避让 y=428 原厂底栏) */
    s_asp.dock_win = lv_obj_create(scr);
    lv_obj_set_pos(s_asp.dock_win, 0, 284);
    lv_obj_set_size(s_asp.dock_win, ZVP_SCREEN_WIDTH, 144);
    lv_obj_set_style_bg_color(s_asp.dock_win, ZVP_COLOR_BG_BLACK, 0);
    lv_obj_set_style_bg_opa(s_asp.dock_win, ZVP_UI_OPA_B1_DEEP, 0);
    lv_obj_set_style_border_width(s_asp.dock_win, 0, 0);
    lv_obj_set_style_radius(s_asp.dock_win, 0, 0);
    lv_obj_set_style_pad_all(s_asp.dock_win, 0, 0);
    lv_obj_clear_flag(s_asp.dock_win, LV_OBJ_FLAG_SCROLLABLE);

    (void)zvp_ui_make_divider(s_asp.dock_win, 0, 0, ZVP_SCREEN_WIDTH, 1, ZVP_UI_OPA_B1_DIVIDER);
    (void)zvp_ui_make_divider(s_asp.dock_win, 0, 91, ZVP_SCREEN_WIDTH, 1, ZVP_UI_OPA_B1_DIVIDER);

    size_t pcnt = 0u;
    const zvp_aspect_preset_t *presets = zvp_aspect_get_presets(&pcnt);
    for (size_t i = 0u; i < pcnt && i < ZVP_ASPECT_PRESET_COUNT; ++i) {
        int32_t row = (int32_t)(i / 6u);
        int32_t col = (int32_t)(i % 6u);
        int32_t bx = 16 + col * 102;
        int32_t by = 6 + row * 44;
        lv_obj_t *pb = lv_button_create(s_asp.dock_win);
        lv_obj_set_pos(pb, bx, by);
        lv_obj_set_size(pb, 98, 40);
        zvp_ui_style_frameless_item(pb);
        lv_obj_add_event_cb(pb, on_wb_preset_clicked, LV_EVENT_CLICKED, (void *)(uintptr_t)i);

        lv_obj_t *pl = zvp_ui_make_label(pb, presets[i].label, &zvp_font_zh18, ZVP_COLOR_TEXT_SUB_B1);
        lv_obj_center(pl);
        s_asp.preset_btns[i] = pb;
        s_asp.preset_lbls[i] = pl;
    }

    s_asp.btn_enable = make_b1_dock_btn(s_asp.dock_win, 16, 96, 106, 42,
                                        ZVP_TR("遮罩: 关", "Mask: OFF", "Tắt", "マスク: 切", "มาส์ก: ปิด", "Mask: OFF", "遮罩: 關"),
                                        on_wb_enable_clicked, NULL, &s_asp.lbl_enable);
    s_asp.btn_style  = make_b1_dock_btn(s_asp.dock_win, 127, 96, 124, 42,
                                        ZVP_TR("浓度", "Style", "Độ mờ", "透過度", "ความทึบ", "Gaya", "濃度"),
                                        on_wb_style_clicked, NULL, &s_asp.lbl_style);
    s_asp.btn_guide  = make_b1_dock_btn(s_asp.dock_win, 256, 96, 122, 42,
                                        ZVP_TR("辅助线", "Guide", "Lưới", "ガイド", "เส้นนำ", "Garis", "輔助線"),
                                        on_wb_guide_clicked, NULL, &s_asp.lbl_guide);
    s_asp.btn_par    = make_b1_dock_btn(s_asp.dock_win, 383, 96, 136, 42,
                                        ZVP_TR("基准", "Base", "Cỡ", "基準", "ฐาน", "Dasar", "基準"),
                                        on_wb_par_clicked, NULL, &s_asp.lbl_par);
    s_asp.btn_done   = make_b1_dock_btn(s_asp.dock_win, 524, 96, 100, 42,
                                        ZVP_TR("完成", "Done", "Xong", "完了", "เสร็จ", "Selesai", "完成"),
                                        on_wb_exit_clicked, NULL, NULL);

    lv_obj_add_flag(s_asp.dock_win, LV_OBJ_FLAG_HIDDEN);
}

void zvp_ui_aspect_workbench_show(zvp_ui_t *ui, const zvp_runtime_t *rt, bool show)
{
    s_asp.visible = show;
    if (s_asp.back_win) {
        if (show) lv_obj_clear_flag(s_asp.back_win, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_asp.back_win, LV_OBJ_FLAG_HIDDEN);
    }
    if (s_asp.dock_win) {
        if (show) lv_obj_clear_flag(s_asp.dock_win, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(s_asp.dock_win, LV_OBJ_FLAG_HIDDEN);
    }
    zvp_ui_set_workbench_active(ui, show);
    if (show) {
        zvp_ui_aspect_workbench_refresh(ui, rt);
        zvp_ui_set_focus_obj(ui, zvp_ui_aspect_workbench_initial_focus());
    }
}

void zvp_ui_aspect_workbench_refresh(zvp_ui_t *ui, const zvp_runtime_t *rt)
{
    (void)ui;
    if (!rt || !s_asp.dock_win) return;

    if (s_asp.lbl_back) {
        char bbuf[40];
        const zvp_aspect_preset_t *cur_p = zvp_aspect_get_current_preset(&rt->aspect);
        snprintf(bbuf, sizeof(bbuf), "< %s", cur_p ? cur_p->label : "");
        zvp_ui_set_label_if_changed(s_asp.lbl_back, bbuf);
    }

    for (size_t i = 0u; i < ZVP_ASPECT_PRESET_COUNT; ++i) {
        lv_obj_t *pb = s_asp.preset_btns[i];
        lv_obj_t *pl = s_asp.preset_lbls[i];
        if (!pb || !pl) continue;
        bool act = (rt->aspect.preset_idx == (uint8_t)i);
        lv_obj_set_style_bg_opa(pb, act ? ZVP_UI_OPA_B1_ACT_TINT : 0, 0);
        lv_obj_set_style_text_color(pl, act ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_TEXT_SUB_B1, 0);
    }

    if (s_asp.lbl_enable) {
        zvp_ui_set_label_if_changed(s_asp.lbl_enable,
                                    rt->aspect.enabled ? ZVP_TR("遮罩: 开", "Mask: ON", "Bật", "マスク: 入", "มาส์ก: เปิด", "Mask: ON", "遮罩: 開")
                                                       : ZVP_TR("遮罩: 关", "Mask: OFF", "Tắt", "マスク: 切", "มาส์ก: ปิด", "Mask: OFF", "遮罩: 關"));
        lv_obj_set_style_text_color(s_asp.lbl_enable,
                                    rt->aspect.enabled ? ZVP_COLOR_FOCUS_AMBER : ZVP_COLOR_WHITE, 0);
    }
    zvp_ui_set_label_if_changed(s_asp.lbl_style, zvp_aspect_style_name(rt->aspect.style));
    zvp_ui_set_label_if_changed(s_asp.lbl_guide, zvp_aspect_guide_name(rt->aspect.guide));
    zvp_ui_set_label_if_changed(s_asp.lbl_par, zvp_aspect_par_mode_name(rt->aspect.par_mode));
}

lv_obj_t *zvp_ui_aspect_workbench_initial_focus(void)
{
    zvp_runtime_t *rt = zvp_runtime_get();
    uint8_t p = (rt && rt->aspect.preset_idx < ZVP_ASPECT_PRESET_COUNT) ? rt->aspect.preset_idx : 0u;
    return s_asp.preset_btns[p] ? s_asp.preset_btns[p] : s_asp.btn_back;
}

bool zvp_ui_aspect_workbench_on_key(zvp_ui_t *ui, zvp_runtime_t *rt, uint32_t act_mask)
{
    if (!s_asp.visible || !ui || !rt) {
        return false;
    }
    lv_obj_t *cur = ui->focused_obj;

    if (cur == s_asp.btn_back) {
        if (act_mask & (ZVP_ACT_NAV_ENTER | ZVP_ACT_NAV_LEFT)) {
            if (s_asp.on_exit) s_asp.on_exit(ui);
            return true;
        }
        if (act_mask & (ZVP_ACT_NAV_DOWN | ZVP_ACT_DIAL_NEXT | ZVP_ACT_NAV_RIGHT)) {
            zvp_ui_set_focus_obj(ui, s_asp.preset_btns[0]);
            return true;
        }
        return true;
    }

    for (size_t i = 0u; i < ZVP_ASPECT_PRESET_COUNT; ++i) {
        if (cur == s_asp.preset_btns[i]) {
            if (act_mask & ZVP_ACT_NAV_ENTER) {
                trigger_aspect_select_preset(rt, (uint8_t)i, "wb_key");
                return true;
            }
            if (act_mask & ZVP_ACT_DIAL_PREV) {
                if (i == 0u) zvp_ui_set_focus_obj(ui, s_asp.btn_back);
                else zvp_ui_set_focus_obj(ui, s_asp.preset_btns[i - 1u]);
                return true;
            }
            if (act_mask & ZVP_ACT_DIAL_NEXT) {
                if (i + 1u < ZVP_ASPECT_PRESET_COUNT) zvp_ui_set_focus_obj(ui, s_asp.preset_btns[i + 1u]);
                else zvp_ui_set_focus_obj(ui, s_asp.btn_enable);
                return true;
            }
            if (act_mask & ZVP_ACT_NAV_LEFT) {
                if (i == 0u || i == 6u) zvp_ui_set_focus_obj(ui, s_asp.btn_back);
                else zvp_ui_set_focus_obj(ui, s_asp.preset_btns[i - 1u]);
                return true;
            }
            if (act_mask & ZVP_ACT_NAV_RIGHT) {
                if (i != 5u && i + 1u < ZVP_ASPECT_PRESET_COUNT) {
                    zvp_ui_set_focus_obj(ui, s_asp.preset_btns[i + 1u]);
                }
                return true;
            }
            if (act_mask & ZVP_ACT_NAV_UP) {
                if (i < 6u) zvp_ui_set_focus_obj(ui, s_asp.btn_back);
                else zvp_ui_set_focus_obj(ui, s_asp.preset_btns[i - 6u]);
                return true;
            }
            if (act_mask & ZVP_ACT_NAV_DOWN) {
                if (i < 6u && (i + 6u) < ZVP_ASPECT_PRESET_COUNT) {
                    zvp_ui_set_focus_obj(ui, s_asp.preset_btns[i + 6u]);
                } else {
                    size_t col = i % 6u;
                    lv_obj_t *row2[5] = {
                        s_asp.btn_enable, s_asp.btn_style, s_asp.btn_guide, s_asp.btn_par, s_asp.btn_done
                    };
                    size_t dst = (col == 0u) ? 0u : (col == 1u) ? 1u : (col <= 3u) ? 2u : (col == 4u) ? 3u : 4u;
                    zvp_ui_set_focus_obj(ui, row2[dst]);
                }
                return true;
            }
            return true;
        }
    }

    lv_obj_t *row2[5] = {
        s_asp.btn_enable, s_asp.btn_style, s_asp.btn_guide, s_asp.btn_par, s_asp.btn_done
    };
    static const uint8_t k_row2_up_idx[5] = { 6u, 7u, 8u, 10u, 11u };
    for (int j = 0; j < 5; ++j) {
        if (cur == row2[j]) {
            if (act_mask & (ZVP_ACT_NAV_LEFT | ZVP_ACT_DIAL_PREV)) {
                if (j > 0) zvp_ui_set_focus_obj(ui, row2[j - 1]);
                else zvp_ui_set_focus_obj(ui, s_asp.preset_btns[ZVP_ASPECT_PRESET_COUNT - 1u]);
                return true;
            }
            if (act_mask & (ZVP_ACT_NAV_RIGHT | ZVP_ACT_DIAL_NEXT)) {
                if (j < 4) zvp_ui_set_focus_obj(ui, row2[j + 1]);
                return true;
            }
            if (act_mask & ZVP_ACT_NAV_UP) {
                zvp_ui_set_focus_obj(ui, s_asp.preset_btns[k_row2_up_idx[j]]);
                return true;
            }
            if (act_mask & ZVP_ACT_NAV_ENTER) {
                if (j == 0) trigger_aspect_toggle(rt, "wb_key");
                else if (j == 1) trigger_aspect_style_cycle(rt, 1, "wb_key");
                else if (j == 2) trigger_aspect_guide_cycle(rt, 1, "wb_key");
                else if (j == 3) trigger_aspect_par_cycle(rt, 1, "wb_key");
                else if (s_asp.on_exit) s_asp.on_exit(ui);
                return true;
            }
            return true;
        }
    }
    return false;
}

void zvp_ui_aspect_format_summary(const zvp_runtime_t *rt, char *buf, size_t cap, bool *out_active)
{
    if (!rt || !buf || cap == 0u) return;
    if (out_active) *out_active = rt->aspect.enabled;
    const zvp_aspect_preset_t *cur_p = zvp_aspect_get_current_preset(&rt->aspect);
    snprintf(buf, cap, "%s · %s\n%s",
             cur_p ? cur_p->label : "--",
             zvp_aspect_style_name(rt->aspect.style),
             zvp_aspect_guide_name(rt->aspect.guide));
}

void zvp_ui_aspect_workbench_reset_state(void)
{
    s_asp.visible = false;
    if (s_asp.back_win) lv_obj_add_flag(s_asp.back_win, LV_OBJ_FLAG_HIDDEN);
    if (s_asp.dock_win) lv_obj_add_flag(s_asp.dock_win, LV_OBJ_FLAG_HIDDEN);
}
