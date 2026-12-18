#include "ui_nav.h"
#include "font_hk_16.h"
#include "moto_icon.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "lvgl.h"

#define LCD_W 240
#define LCD_H 284

/* V2 Safe-Padded 172px Map Layout */
#define TOP_BAR_H           60
#define MAP_Y0              60
#define MAP_H               172
#define BOT_BAR_H           (LCD_H - (MAP_Y0 + MAP_H)) /* 52 */
#define MAP_RIDER_X         120
#define MAP_RIDER_Y_LOW     130 /* screen y = 190 (cruising / single-lane) */
#define MAP_RIDER_Y_HIGH    104 /* screen y = 164 (floating lane pill visible) */

#define UI_MAX_LANES_SHOW   5
#define UI_MAX_BRANCHES     6
#define FLOAT_LANE_Y        128 /* relative inside map_cont -> screen y=188..230 */
#define FLOAT_LANE_H        42

static ui_page_t s_page = UI_PAGE_NAV;
static uint8_t s_zoom_idx = 1; /* 0:100m, 1:200m, 2:500m */
static bool s_touch_locked = false;
static volatile ui_action_t s_pending_action = UI_ACTION_NONE;

/* Root pages */
static lv_obj_t *s_page_nav = NULL;
static lv_obj_t *s_page_tel = NULL;

/* Nav Top Bar (y = 0..60, safe x = 24..216, y >= 14) */
static lv_obj_t *s_top_bar = NULL;
static lv_obj_t *s_turn_line = NULL;
static lv_point_precise_t s_turn_pts[6];
static lv_obj_t *s_lbl_dist = NULL;
static lv_obj_t *s_lbl_speed = NULL;
static lv_obj_t *s_lbl_kmh = NULL;
static lv_obj_t *s_lbl_batt_top = NULL;

/* Nav Middle Map (y = 60..232, height = 172px) */
static lv_obj_t *s_map_cont = NULL;
static lv_obj_t *s_ring_circle = NULL;
static lv_obj_t *s_roundabout_circle = NULL;
static lv_obj_t *s_branch_lines[UI_MAX_BRANCHES];
static lv_point_precise_t s_branch_pts[UI_MAX_BRANCHES][2];
static lv_obj_t *s_route_glow = NULL;
static lv_obj_t *s_route_core = NULL;
static lv_point_precise_t s_route_pts[NAV_MAX_ROUTE_PTS];
static lv_obj_t *s_rider_tri = NULL;
static lv_point_precise_t s_rider_pts[4];
static lv_obj_t *s_comp_bg = NULL;
static lv_obj_t *s_compass_n_line = NULL;
static lv_obj_t *s_compass_s_line = NULL;
static lv_point_precise_t s_compass_n_pts[2];
static lv_point_precise_t s_compass_s_pts[2];
static lv_obj_t *s_lbl_n = NULL;
static lv_obj_t *s_zoom_pill = NULL;
static lv_obj_t *s_lbl_zoom = NULL;
static lv_obj_t *s_cam_badge = NULL;
static lv_obj_t *s_lbl_cam = NULL;
static lv_obj_t *s_cam_border = NULL;

/* Enlarged Dynamic Floating Lane Guidance Pill (dist <= 250m & lanes >= 2) */
static lv_obj_t *s_float_lane_box = NULL;
static lv_obj_t *s_lane_dividers[UI_MAX_LANES_SHOW - 1];
static lv_point_precise_t s_lane_div_pts[UI_MAX_LANES_SHOW - 1][2];
static lv_obj_t *s_lane_lines[UI_MAX_LANES_SHOW];
static lv_point_precise_t s_lane_pts[UI_MAX_LANES_SHOW][6];

/* Clean Centered Bottom Bar (y = 232..284, safe x = 32..208) */
static lv_obj_t *s_bot_bar = NULL;
static lv_obj_t *s_lbl_road = NULL;
static lv_obj_t *s_lbl_status = NULL;

/* Telemetry & Hero SC77 Page (no top header, single-row degrees, one-row bottom) */
static lv_obj_t *s_lean_arc = NULL;
static lv_obj_t *s_road_line = NULL;
static lv_point_precise_t s_road_line_pts[2] = {{10, 146}, {230, 146}};
static lv_obj_t *s_tick_line = NULL;
static lv_point_precise_t s_tick_line_pts[2] = {{120, 26}, {120, 40}};
static lv_obj_t *s_moto_img = NULL;
static lv_obj_t *s_lbl_lean_max_l = NULL;
static lv_obj_t *s_lbl_lean = NULL;
static lv_obj_t *s_lbl_lean_max_r = NULL;
static lv_obj_t *s_btn_batt = NULL;
static lv_obj_t *s_lbl_tel_batt = NULL;
static lv_obj_t *s_lbl_tel_volt = NULL;
static lv_obj_t *s_btn_theme = NULL;
static lv_obj_t *s_lbl_tel_theme = NULL;
static lv_obj_t *s_btn_bri = NULL;
static lv_obj_t *s_lbl_tel_bri = NULL;
static uint64_t s_zero_toast_until_ms = 0;

static void post_action(ui_action_t act)
{
    if (!s_touch_locked) {
        s_pending_action = act;
    }
}

static void on_top_click(lv_event_t *e) { (void)e; post_action(UI_ACTION_CYCLE_BRIGHTNESS); }
static void on_map_click(lv_event_t *e) { (void)e; post_action(UI_ACTION_CYCLE_ZOOM); }
static void on_bot_click(lv_event_t *e) { (void)e; post_action(UI_ACTION_TOGGLE_PAGE); }
static void on_lean_click(lv_event_t *e) { (void)e; post_action(UI_ACTION_RESET_MAX_LEAN); }
static void on_lean_long_press(lv_event_t *e) { (void)e; post_action(UI_ACTION_ZERO_IMU); }
static void on_theme_toggle(lv_event_t *e) { (void)e; post_action(UI_ACTION_TOGGLE_THEME); }
static void on_bri_click(lv_event_t *e) { (void)e; post_action(UI_ACTION_CYCLE_BRIGHTNESS); }
static void on_back_click(lv_event_t *e) { (void)e; post_action(UI_ACTION_TOGGLE_PAGE); }

static void apply_theme(bool light)
{
    lv_obj_t *scr = lv_screen_active();
    lv_color_t map_bg = lv_color_hex(light ? 0xF1F5F9 : 0x000000);
    lv_color_t bar_bg = lv_color_hex(light ? 0xFFFFFF : 0x0B0F14);
    lv_color_t bar_bd = lv_color_hex(light ? 0xCBD5E1 : 0x1F2937);
    lv_color_t pri_tx = lv_color_hex(light ? 0x0F172A : 0xFFFFFF);
    lv_color_t sec_tx = lv_color_hex(light ? 0x475569 : 0x9CA3AF);
    lv_color_t road_col = lv_color_hex(light ? 0x94A3B8 : 0x374151);

    lv_obj_set_style_bg_color(scr, map_bg, 0);
    lv_obj_set_style_bg_color(s_page_nav, map_bg, 0);
    lv_obj_set_style_bg_color(s_map_cont, map_bg, 0);

    lv_obj_set_style_bg_color(s_top_bar, bar_bg, 0);
    lv_obj_set_style_border_color(s_top_bar, bar_bd, 0);
    lv_obj_set_style_line_color(s_turn_line, lv_color_hex(light ? 0x16A34A : 0x22C55E), 0);
    lv_obj_set_style_text_color(s_lbl_dist, pri_tx, 0);
    lv_obj_set_style_text_color(s_lbl_speed, lv_color_hex(light ? 0x0284C7 : 0x38BDF8), 0);
    lv_obj_set_style_text_color(s_lbl_kmh, sec_tx, 0);

    lv_obj_set_style_border_color(s_ring_circle, lv_color_hex(light ? 0xCBD5E1 : 0x1E293B), 0);
    lv_obj_set_style_bg_color(s_roundabout_circle, map_bg, 0);
    lv_obj_set_style_border_color(s_roundabout_circle, road_col, 0);
    for (int i = 0; i < UI_MAX_BRANCHES; i++) {
        lv_obj_set_style_line_color(s_branch_lines[i], road_col, 0);
    }
    lv_obj_set_style_line_color(s_route_glow, lv_color_hex(light ? 0x15803D : 0x16A34A), 0);
    lv_obj_set_style_line_color(s_route_core, lv_color_hex(light ? 0x4ADE80 : 0x86EFAC), 0);
    lv_obj_set_style_line_color(s_rider_tri, lv_color_hex(light ? 0xEA580C : 0xFACC15), 0);

    lv_obj_set_style_bg_color(s_comp_bg, lv_color_hex(light ? 0xFFFFFF : 0x111827), 0);
    lv_obj_set_style_border_color(s_comp_bg, bar_bd, 0);
    lv_obj_set_style_line_color(s_compass_s_line, sec_tx, 0);
    lv_obj_set_style_text_color(s_lbl_n, sec_tx, 0);

    lv_obj_set_style_bg_color(s_zoom_pill, lv_color_hex(light ? 0xFFFFFF : 0x111827), 0);
    lv_obj_set_style_border_color(s_zoom_pill, bar_bd, 0);
    lv_obj_set_style_text_color(s_lbl_zoom, lv_color_hex(light ? 0x1E293B : 0xD1D5DB), 0);

    lv_obj_set_style_bg_color(s_float_lane_box, lv_color_hex(light ? 0xFFFFFF : 0x0F172A), 0);
    lv_obj_set_style_border_color(s_float_lane_box, lv_color_hex(light ? 0xCBD5E1 : 0x334155), 0);
    for (int i = 0; i < UI_MAX_LANES_SHOW - 1; i++) {
        lv_obj_set_style_line_color(s_lane_dividers[i], lv_color_hex(light ? 0xCBD5E1 : 0x1E293B), 0);
    }

    lv_obj_set_style_bg_color(s_bot_bar, bar_bg, 0);
    lv_obj_set_style_border_color(s_bot_bar, bar_bd, 0);
    lv_obj_set_style_text_color(s_lbl_road, pri_tx, 0);
    lv_obj_set_style_text_color(s_lbl_status, sec_tx, 0);

    /* Page 2: SC77 Telemetry + Bottom Pills */
    lv_obj_set_style_bg_color(s_page_tel, lv_color_hex(light ? 0xF8FAFC : 0x05070A), 0);
    lv_obj_set_style_line_color(s_road_line, lv_color_hex(light ? 0xCBD5E1 : 0x374151), 0);
    lv_obj_set_style_line_color(s_tick_line, sec_tx, 0);
    lv_obj_set_style_arc_color(s_lean_arc, lv_color_hex(light ? 0xCBD5E1 : 0x1F2937), LV_PART_MAIN);
    lv_obj_set_style_text_color(s_lbl_lean_max_l, lv_color_hex(light ? 0x059669 : 0x34D399), 0);
    lv_obj_set_style_text_color(s_lbl_lean_max_r, lv_color_hex(light ? 0x059669 : 0x34D399), 0);

    lv_obj_set_style_bg_color(s_btn_batt, lv_color_hex(light ? 0xFFFFFF : 0x111827), 0);
    lv_obj_set_style_border_color(s_btn_batt, bar_bd, 0);
    lv_obj_set_style_text_color(s_lbl_tel_volt, sec_tx, 0);

    lv_obj_set_style_bg_color(s_btn_theme, lv_color_hex(light ? 0xFEF3C7 : 0x1E293B), 0);
    lv_obj_set_style_border_color(s_btn_theme, lv_color_hex(light ? 0xF59E0B : 0x334155), 0);
    lv_obj_set_style_text_color(s_lbl_tel_theme, lv_color_hex(light ? 0x92400E : 0xE2E8F0), 0);
    lv_label_set_text(s_lbl_tel_theme, light ? "日間" : "夜間");

    lv_obj_set_style_bg_color(s_btn_bri, lv_color_hex(light ? 0xFFFFFF : 0x1E293B), 0);
    lv_obj_set_style_border_color(s_btn_bri, lv_color_hex(light ? 0xCBD5E1 : 0x334155), 0);
    lv_obj_set_style_text_color(s_lbl_tel_bri, pri_tx, 0);
}

static void style_clean_box(lv_obj_t *obj, uint32_t bg_hex)
{
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_radius(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(bg_hex), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
}

static void update_turn_arrow(uint8_t turn_icon)
{
    /* Coordinates padded inside x = 22..50, y = 16..48 */
    int cnt = 5;
    switch (turn_icon) {
    case TURN_RIGHT:
    case TURN_SHARP_RIGHT:
        s_turn_pts[0] = (lv_point_precise_t){24, 44};
        s_turn_pts[1] = (lv_point_precise_t){24, 22};
        s_turn_pts[2] = (lv_point_precise_t){44, 22};
        s_turn_pts[3] = (lv_point_precise_t){37, 16};
        s_turn_pts[4] = (lv_point_precise_t){44, 22};
        s_turn_pts[5] = (lv_point_precise_t){37, 28};
        cnt = 6;
        break;
    case TURN_LEFT:
    case TURN_SHARP_LEFT:
        s_turn_pts[0] = (lv_point_precise_t){44, 44};
        s_turn_pts[1] = (lv_point_precise_t){44, 22};
        s_turn_pts[2] = (lv_point_precise_t){24, 22};
        s_turn_pts[3] = (lv_point_precise_t){31, 16};
        s_turn_pts[4] = (lv_point_precise_t){24, 22};
        s_turn_pts[5] = (lv_point_precise_t){31, 28};
        cnt = 6;
        break;
    case TURN_SLIGHT_RIGHT:
    case TURN_FORK:
        s_turn_pts[0] = (lv_point_precise_t){26, 44};
        s_turn_pts[1] = (lv_point_precise_t){26, 31};
        s_turn_pts[2] = (lv_point_precise_t){42, 18};
        s_turn_pts[3] = (lv_point_precise_t){33, 18};
        s_turn_pts[4] = (lv_point_precise_t){42, 18};
        s_turn_pts[5] = (lv_point_precise_t){42, 27};
        cnt = 6;
        break;
    case TURN_SLIGHT_LEFT:
        s_turn_pts[0] = (lv_point_precise_t){42, 44};
        s_turn_pts[1] = (lv_point_precise_t){42, 31};
        s_turn_pts[2] = (lv_point_precise_t){26, 18};
        s_turn_pts[3] = (lv_point_precise_t){35, 18};
        s_turn_pts[4] = (lv_point_precise_t){26, 18};
        s_turn_pts[5] = (lv_point_precise_t){26, 27};
        cnt = 6;
        break;
    case TURN_UTURN:
        s_turn_pts[0] = (lv_point_precise_t){42, 44};
        s_turn_pts[1] = (lv_point_precise_t){42, 20};
        s_turn_pts[2] = (lv_point_precise_t){26, 20};
        s_turn_pts[3] = (lv_point_precise_t){26, 38};
        s_turn_pts[4] = (lv_point_precise_t){21, 31};
        s_turn_pts[5] = (lv_point_precise_t){31, 31};
        cnt = 6;
        break;
    default: /* STRAIGHT / ROUNDABOUT / MERGE / ARRIVE */
        s_turn_pts[0] = (lv_point_precise_t){34, 46};
        s_turn_pts[1] = (lv_point_precise_t){34, 16};
        s_turn_pts[2] = (lv_point_precise_t){26, 24};
        s_turn_pts[3] = (lv_point_precise_t){34, 16};
        s_turn_pts[4] = (lv_point_precise_t){42, 24};
        cnt = 5;
        break;
    }
    lv_line_set_points(s_turn_line, s_turn_pts, cnt);
}

static void draw_floating_lane_arrow(int idx, int cx, uint8_t lane_mask, bool light)
{
    bool valid = (lane_mask & LANE_VALID_BIT) != 0;
    lv_color_t fg = valid ? lv_color_hex(light ? 0x16A34A : 0x22C55E)
                          : lv_color_hex(light ? 0x94A3B8 : 0x4B5563);
    int sw = valid ? 4 : 3;
    int cy = FLOAT_LANE_H / 2; /* 21 */
    int cnt = 5;

    lv_obj_set_style_line_color(s_lane_lines[idx], fg, 0);
    lv_obj_set_style_line_width(s_lane_lines[idx], sw, 0);

    if (lane_mask & LANE_DIR_RIGHT) {
        s_lane_pts[idx][0] = (lv_point_precise_t){cx - 5, cy + 12};
        s_lane_pts[idx][1] = (lv_point_precise_t){cx - 5, cy - 3};
        s_lane_pts[idx][2] = (lv_point_precise_t){cx + 9, cy - 3};
        s_lane_pts[idx][3] = (lv_point_precise_t){cx + 3, cy - 9};
        s_lane_pts[idx][4] = (lv_point_precise_t){cx + 9, cy - 3};
        s_lane_pts[idx][5] = (lv_point_precise_t){cx + 3, cy + 3};
        cnt = 6;
    } else if (lane_mask & LANE_DIR_LEFT) {
        s_lane_pts[idx][0] = (lv_point_precise_t){cx + 5, cy + 12};
        s_lane_pts[idx][1] = (lv_point_precise_t){cx + 5, cy - 3};
        s_lane_pts[idx][2] = (lv_point_precise_t){cx - 9, cy - 3};
        s_lane_pts[idx][3] = (lv_point_precise_t){cx - 3, cy - 9};
        s_lane_pts[idx][4] = (lv_point_precise_t){cx - 9, cy - 3};
        s_lane_pts[idx][5] = (lv_point_precise_t){cx - 3, cy + 3};
        cnt = 6;
    } else if (lane_mask & LANE_DIR_SLIGHT_RIGHT) {
        s_lane_pts[idx][0] = (lv_point_precise_t){cx - 4, cy + 12};
        s_lane_pts[idx][1] = (lv_point_precise_t){cx - 4, cy + 2};
        s_lane_pts[idx][2] = (lv_point_precise_t){cx + 8, cy - 10};
        s_lane_pts[idx][3] = (lv_point_precise_t){cx + 1, cy - 10};
        s_lane_pts[idx][4] = (lv_point_precise_t){cx + 8, cy - 10};
        s_lane_pts[idx][5] = (lv_point_precise_t){cx + 8, cy - 3};
        cnt = 6;
    } else if (lane_mask & LANE_DIR_SLIGHT_LEFT) {
        s_lane_pts[idx][0] = (lv_point_precise_t){cx + 4, cy + 12};
        s_lane_pts[idx][1] = (lv_point_precise_t){cx + 4, cy + 2};
        s_lane_pts[idx][2] = (lv_point_precise_t){cx - 8, cy - 10};
        s_lane_pts[idx][3] = (lv_point_precise_t){cx - 1, cy - 10};
        s_lane_pts[idx][4] = (lv_point_precise_t){cx - 8, cy - 10};
        s_lane_pts[idx][5] = (lv_point_precise_t){cx - 8, cy - 3};
        cnt = 6;
    } else {
        s_lane_pts[idx][0] = (lv_point_precise_t){cx, cy + 12};
        s_lane_pts[idx][1] = (lv_point_precise_t){cx, cy - 11};
        s_lane_pts[idx][2] = (lv_point_precise_t){cx - 6, cy - 5};
        s_lane_pts[idx][3] = (lv_point_precise_t){cx, cy - 11};
        s_lane_pts[idx][4] = (lv_point_precise_t){cx + 6, cy - 5};
        cnt = 5;
    }
    lv_line_set_points(s_lane_lines[idx], s_lane_pts[idx], cnt);
    lv_obj_remove_flag(s_lane_lines[idx], LV_OBJ_FLAG_HIDDEN);
}

static void update_rider_geometry(int32_t rider_y)
{
    lv_obj_set_pos(s_ring_circle, MAP_RIDER_X - 56, rider_y - 56);
    s_rider_pts[0] = (lv_point_precise_t){MAP_RIDER_X, rider_y - 12};
    s_rider_pts[1] = (lv_point_precise_t){MAP_RIDER_X - 9, rider_y + 9};
    s_rider_pts[2] = (lv_point_precise_t){MAP_RIDER_X + 9, rider_y + 9};
    s_rider_pts[3] = (lv_point_precise_t){MAP_RIDER_X, rider_y - 12};
    lv_line_set_points(s_rider_tri, s_rider_pts, 4);
}

void ui_nav_init(void)
{
    lv_obj_t *scr = lv_screen_active();
    style_clean_box(scr, 0x000000);

    /* ==================== PAGE 1: NAVIGATION ==================== */
    s_page_nav = lv_obj_create(scr);
    lv_obj_set_size(s_page_nav, LCD_W, LCD_H);
    style_clean_box(s_page_nav, 0x000000);

    /* Middle Map Container (y = 60..232, height = 172px) */
    s_map_cont = lv_obj_create(s_page_nav);
    lv_obj_set_pos(s_map_cont, 0, MAP_Y0);
    lv_obj_set_size(s_map_cont, LCD_W, MAP_H);
    style_clean_box(s_map_cont, 0x000000);
    lv_obj_add_flag(s_map_cont, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_map_cont, on_map_click, LV_EVENT_CLICKED, NULL);

    /* Subtle range ring around rider */
    s_ring_circle = lv_obj_create(s_map_cont);
    lv_obj_set_size(s_ring_circle, 112, 112);
    lv_obj_set_pos(s_ring_circle, MAP_RIDER_X - 56, MAP_RIDER_Y_LOW - 56);
    lv_obj_remove_flag(s_ring_circle, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(s_ring_circle, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(s_ring_circle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_ring_circle, 1, 0);
    lv_obj_set_style_border_color(s_ring_circle, lv_color_hex(0x1E293B), 0);

    /* Roundabout ring (shown only for TURN_ROUNDABOUT) */
    s_roundabout_circle = lv_obj_create(s_map_cont);
    lv_obj_set_size(s_roundabout_circle, 60, 60);
    lv_obj_set_pos(s_roundabout_circle, MAP_RIDER_X - 30, 36);
    lv_obj_remove_flag(s_roundabout_circle, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(s_roundabout_circle, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_roundabout_circle, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_roundabout_circle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_roundabout_circle, 10, 0);
    lv_obj_set_style_border_color(s_roundabout_circle, lv_color_hex(0x374151), 0);
    lv_obj_add_flag(s_roundabout_circle, LV_OBJ_FLAG_HIDDEN);

    /* Branch / cross-road vector lines (locked to full map container size to prevent LVGL clipping) */
    for (int i = 0; i < UI_MAX_BRANCHES; i++) {
        s_branch_lines[i] = lv_line_create(s_map_cont);
        lv_obj_set_pos(s_branch_lines[i], 0, 0);
        lv_obj_set_size(s_branch_lines[i], LCD_W, MAP_H);
        lv_obj_set_style_line_width(s_branch_lines[i], 10, 0);
        lv_obj_set_style_line_color(s_branch_lines[i], lv_color_hex(0x374151), 0);
        lv_obj_set_style_line_rounded(s_branch_lines[i], true, 0);
        lv_obj_add_flag(s_branch_lines[i], LV_OBJ_FLAG_HIDDEN);
    }

    /* Route glow + crisp core (full map container bounds) */
    s_route_glow = lv_line_create(s_map_cont);
    lv_obj_set_pos(s_route_glow, 0, 0);
    lv_obj_set_size(s_route_glow, LCD_W, MAP_H);
    lv_obj_set_style_line_width(s_route_glow, 9, 0);
    lv_obj_set_style_line_color(s_route_glow, lv_color_hex(0x16A34A), 0);
    lv_obj_set_style_line_rounded(s_route_glow, true, 0);

    s_route_core = lv_line_create(s_map_cont);
    lv_obj_set_pos(s_route_core, 0, 0);
    lv_obj_set_size(s_route_core, LCD_W, MAP_H);
    lv_obj_set_style_line_width(s_route_core, 3, 0);
    lv_obj_set_style_line_color(s_route_core, lv_color_hex(0x86EFAC), 0);
    lv_obj_set_style_line_rounded(s_route_core, true, 0);

    /* Rider position triangle */
    s_rider_tri = lv_line_create(s_map_cont);
    lv_obj_set_style_line_width(s_rider_tri, 4, 0);
    lv_obj_set_style_line_color(s_rider_tri, lv_color_hex(0xFACC15), 0);
    lv_obj_set_style_line_rounded(s_rider_tri, true, 0);
    update_rider_geometry(MAP_RIDER_Y_LOW);

    /* North Compass (top-left of map: center at 28, 18 inside map_cont) */
    s_comp_bg = lv_obj_create(s_map_cont);
    lv_obj_set_size(s_comp_bg, 26, 26);
    lv_obj_set_pos(s_comp_bg, 15, 5);
    style_clean_box(s_comp_bg, 0x111827);
    lv_obj_set_style_radius(s_comp_bg, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_comp_bg, 1, 0);
    lv_obj_set_style_border_color(s_comp_bg, lv_color_hex(0x374151), 0);
    lv_obj_remove_flag(s_comp_bg, LV_OBJ_FLAG_CLICKABLE);

    s_compass_s_line = lv_line_create(s_map_cont);
    lv_obj_set_style_line_width(s_compass_s_line, 3, 0);
    lv_obj_set_style_line_color(s_compass_s_line, lv_color_hex(0x6B7280), 0);
    lv_obj_set_style_line_rounded(s_compass_s_line, true, 0);

    s_compass_n_line = lv_line_create(s_map_cont);
    lv_obj_set_style_line_width(s_compass_n_line, 3, 0);
    lv_obj_set_style_line_color(s_compass_n_line, lv_color_hex(0xEF4444), 0);
    lv_obj_set_style_line_rounded(s_compass_n_line, true, 0);

    s_lbl_n = lv_label_create(s_map_cont);
    lv_obj_set_pos(s_lbl_n, 18, 32);
    lv_obj_set_width(s_lbl_n, 20);
    lv_obj_set_style_text_align(s_lbl_n, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_lbl_n, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_lbl_n, lv_color_hex(0x9CA3AF), 0);
    lv_label_set_text(s_lbl_n, "N");

    /* Zoom Pill neatly under North Compass (x=12..58, y=50..72 inside map_cont) */
    s_zoom_pill = lv_obj_create(s_map_cont);
    lv_obj_set_size(s_zoom_pill, 46, 22);
    lv_obj_set_pos(s_zoom_pill, 12, 50);
    style_clean_box(s_zoom_pill, 0x111827);
    lv_obj_set_style_radius(s_zoom_pill, 5, 0);
    lv_obj_set_style_border_width(s_zoom_pill, 1, 0);
    lv_obj_set_style_border_color(s_zoom_pill, lv_color_hex(0x374151), 0);
    lv_obj_remove_flag(s_zoom_pill, LV_OBJ_FLAG_CLICKABLE);
    s_lbl_zoom = lv_label_create(s_zoom_pill);
    lv_obj_set_style_text_font(s_lbl_zoom, &font_hk_16, 0);
    lv_obj_set_style_text_color(s_lbl_zoom, lv_color_hex(0xD1D5DB), 0);
    lv_label_set_text(s_lbl_zoom, "200米");
    lv_obj_center(s_lbl_zoom);

    /* Speed Camera Badge (top-right inside map_cont) */
    s_cam_badge = lv_obj_create(s_map_cont);
    lv_obj_set_size(s_cam_badge, 80, 26);
    lv_obj_set_pos(s_cam_badge, LCD_W - 96, 6);
    style_clean_box(s_cam_badge, 0xDC2626);
    lv_obj_set_style_radius(s_cam_badge, 6, 0);
    lv_obj_set_style_border_width(s_cam_badge, 1, 0);
    lv_obj_set_style_border_color(s_cam_badge, lv_color_hex(0xFECACA), 0);
    lv_obj_remove_flag(s_cam_badge, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_cam_badge, LV_OBJ_FLAG_HIDDEN);
    s_lbl_cam = lv_label_create(s_cam_badge);
    lv_obj_set_style_text_font(s_lbl_cam, &font_hk_16, 0);
    lv_obj_set_style_text_color(s_lbl_cam, lv_color_hex(0xFFFFFF), 0);
    lv_label_set_text(s_lbl_cam, "快相 70");
    lv_obj_center(s_lbl_cam);

    /* Enlarged Dynamic Floating Lane Guidance Pill (y = 128..170 inside map_cont) */
    s_float_lane_box = lv_obj_create(s_map_cont);
    lv_obj_set_pos(s_float_lane_box, 30, FLOAT_LANE_Y);
    lv_obj_set_size(s_float_lane_box, 180, FLOAT_LANE_H);
    style_clean_box(s_float_lane_box, 0x0F172A);
    lv_obj_set_style_bg_opa(s_float_lane_box, LV_OPA_90, 0);
    lv_obj_set_style_radius(s_float_lane_box, 11, 0);
    lv_obj_set_style_border_width(s_float_lane_box, 1, 0);
    lv_obj_set_style_border_color(s_float_lane_box, lv_color_hex(0x334155), 0);
    lv_obj_remove_flag(s_float_lane_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_float_lane_box, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < UI_MAX_LANES_SHOW - 1; i++) {
        s_lane_dividers[i] = lv_line_create(s_float_lane_box);
        lv_obj_set_style_line_width(s_lane_dividers[i], 1, 0);
        lv_obj_set_style_line_color(s_lane_dividers[i], lv_color_hex(0x1E293B), 0);
        lv_obj_add_flag(s_lane_dividers[i], LV_OBJ_FLAG_HIDDEN);
    }
    for (int i = 0; i < UI_MAX_LANES_SHOW; i++) {
        s_lane_lines[i] = lv_line_create(s_float_lane_box);
        lv_obj_set_style_line_rounded(s_lane_lines[i], true, 0);
        lv_obj_add_flag(s_lane_lines[i], LV_OBJ_FLAG_HIDDEN);
    }

    /* TOP BAR (y = 0..60, safe corner padding x = 24..216, y >= 14) */
    s_top_bar = lv_obj_create(s_page_nav);
    lv_obj_set_pos(s_top_bar, 0, 0);
    lv_obj_set_size(s_top_bar, LCD_W, TOP_BAR_H);
    style_clean_box(s_top_bar, 0x0B0F14);
    lv_obj_set_style_border_side(s_top_bar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(s_top_bar, 1, 0);
    lv_obj_set_style_border_color(s_top_bar, lv_color_hex(0x1F2937), 0);
    lv_obj_add_flag(s_top_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_top_bar, on_top_click, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(s_top_bar, on_theme_toggle, LV_EVENT_LONG_PRESSED, NULL);

    s_turn_line = lv_line_create(s_top_bar);
    lv_obj_set_style_line_width(s_turn_line, 5, 0);
    lv_obj_set_style_line_color(s_turn_line, lv_color_hex(0x22C55E), 0);
    lv_obj_set_style_line_rounded(s_turn_line, true, 0);

    s_lbl_dist = lv_label_create(s_top_bar);
    lv_obj_set_pos(s_lbl_dist, 54, 22);
    lv_obj_set_width(s_lbl_dist, 72);
    lv_label_set_long_mode(s_lbl_dist, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(s_lbl_dist, &font_hk_16, 0);
    lv_obj_set_style_text_color(s_lbl_dist, lv_color_hex(0xFFFFFF), 0);
    lv_label_set_text(s_lbl_dist, "180 米");

    s_lbl_speed = lv_label_create(s_top_bar);
    lv_obj_set_pos(s_lbl_speed, 124, 14);
    lv_obj_set_width(s_lbl_speed, 44);
    lv_obj_set_style_text_align(s_lbl_speed, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(s_lbl_speed, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_lbl_speed, lv_color_hex(0x38BDF8), 0);
    lv_label_set_text(s_lbl_speed, "54");

    s_lbl_kmh = lv_label_create(s_top_bar);
    lv_obj_set_pos(s_lbl_kmh, 124, 36);
    lv_obj_set_width(s_lbl_kmh, 44);
    lv_obj_set_style_text_align(s_lbl_kmh, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(s_lbl_kmh, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_lbl_kmh, lv_color_hex(0x9CA3AF), 0);
    lv_label_set_text(s_lbl_kmh, "km/h");

    /* Top-right live Battery % safely inside x=216 */
    s_lbl_batt_top = lv_label_create(s_top_bar);
    lv_obj_set_pos(s_lbl_batt_top, 172, 22);
    lv_obj_set_width(s_lbl_batt_top, 44);
    lv_obj_set_style_text_align(s_lbl_batt_top, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(s_lbl_batt_top, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_lbl_batt_top, lv_color_hex(0x4ADE80), 0);
    lv_label_set_text(s_lbl_batt_top, "USB");

    /* CLEAN CENTERED BOTTOM BAR (y = 232..284, safe inside x = 32..208) */
    s_bot_bar = lv_obj_create(s_page_nav);
    lv_obj_set_pos(s_bot_bar, 0, MAP_Y0 + MAP_H);
    lv_obj_set_size(s_bot_bar, LCD_W, BOT_BAR_H);
    style_clean_box(s_bot_bar, 0x0B0F14);
    lv_obj_set_style_border_side(s_bot_bar, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(s_bot_bar, 1, 0);
    lv_obj_set_style_border_color(s_bot_bar, lv_color_hex(0x1F2937), 0);
    lv_obj_add_flag(s_bot_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_bot_bar, on_bot_click, LV_EVENT_CLICKED, NULL);

    s_lbl_road = lv_label_create(s_bot_bar);
    lv_obj_set_pos(s_lbl_road, 32, 6);
    lv_obj_set_width(s_lbl_road, 176);
    lv_label_set_long_mode(s_lbl_road, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(s_lbl_road, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_lbl_road, &font_hk_16, 0);
    lv_obj_set_style_text_color(s_lbl_road, lv_color_hex(0xFFFFFF), 0);
    lv_label_set_text(s_lbl_road, "彌敦道");

    s_lbl_status = lv_label_create(s_bot_bar);
    lv_obj_set_pos(s_lbl_status, 32, 27);
    lv_obj_set_width(s_lbl_status, 176);
    lv_label_set_long_mode(s_lbl_status, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_align(s_lbl_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_lbl_status, &font_hk_16, 0);
    lv_obj_set_style_text_color(s_lbl_status, lv_color_hex(0x9CA3AF), 0);
    lv_label_set_text(s_lbl_status, "示範 · 剩12分 · 22:53");

    /* Red alert frame matching physical R=46 corners */
    s_cam_border = lv_obj_create(s_page_nav);
    lv_obj_set_pos(s_cam_border, 2, 2);
    lv_obj_set_size(s_cam_border, LCD_W - 4, LCD_H - 4);
    lv_obj_remove_flag(s_cam_border, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(s_cam_border, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(s_cam_border, 46, 0);
    lv_obj_set_style_border_width(s_cam_border, 4, 0);
    lv_obj_set_style_border_color(s_cam_border, lv_color_hex(0xEF4444), 0);
    lv_obj_add_flag(s_cam_border, LV_OBJ_FLAG_HIDDEN);

    /* ==================== PAGE 2: HERO SC77 + ZEROING + ONE-ROW FOOTER ==================== */
    s_page_tel = lv_obj_create(scr);
    lv_obj_set_size(s_page_tel, LCD_W, LCD_H);
    style_clean_box(s_page_tel, 0x05070A);
    lv_obj_add_flag(s_page_tel, LV_OBJ_FLAG_HIDDEN);

    /* Full-width Road line under SC77 front tire contact patch (y = 146) + 0 deg tick */
    s_road_line = lv_line_create(s_page_tel);
    lv_obj_set_style_line_width(s_road_line, 2, 0);
    lv_obj_set_style_line_color(s_road_line, lv_color_hex(0x374151), 0);
    lv_line_set_points(s_road_line, s_road_line_pts, 2);

    s_tick_line = lv_line_create(s_page_tel);
    lv_obj_set_style_line_width(s_tick_line, 2, 0);
    lv_obj_set_style_line_color(s_tick_line, lv_color_hex(0x6B7280), 0);
    lv_line_set_points(s_tick_line, s_tick_line_pts, 2);

    /* Full-width Semi-circular Lean Angle Arc centered at (120, 146), d = 224 -> (8, 34) */
    s_lean_arc = lv_arc_create(s_page_tel);
    lv_obj_set_size(s_lean_arc, 224, 224);
    lv_obj_set_pos(s_lean_arc, 8, 34);
    lv_arc_set_bg_angles(s_lean_arc, 180, 360);
    lv_arc_set_range(s_lean_arc, -45, 45);
    lv_arc_set_mode(s_lean_arc, LV_ARC_MODE_SYMMETRICAL);
    lv_arc_set_value(s_lean_arc, 0);
    lv_obj_remove_style(s_lean_arc, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(s_lean_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(s_lean_arc, 12, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_lean_arc, lv_color_hex(0x1F2937), LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_lean_arc, 12, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_lean_arc, lv_color_hex(0xFACC15), LV_PART_INDICATOR);

    /* 4x Enlarged Honda CBR1000RR Fireblade SP (SC77) Front-View Sprite (74x104, pivot 37,103 -> 120,146) */
    s_moto_img = lv_image_create(s_page_tel);
    lv_image_set_src(s_moto_img, &moto_icon);
    lv_obj_set_pos(s_moto_img, 83, 43);
    lv_image_set_pivot(s_moto_img, 37, 103);
    lv_image_set_antialias(s_moto_img, true);

    /* Single Row of Degree Readouts (y = 176..196, zero clutter) */
    s_lbl_lean_max_l = lv_label_create(s_page_tel);
    lv_obj_set_pos(s_lbl_lean_max_l, 14, 178);
    lv_obj_set_width(s_lbl_lean_max_l, 66);
    lv_obj_set_style_text_align(s_lbl_lean_max_l, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_font(s_lbl_lean_max_l, &font_hk_16, 0);
    lv_obj_set_style_text_color(s_lbl_lean_max_l, lv_color_hex(0x34D399), 0);
    lv_label_set_text(s_lbl_lean_max_l, "左最 0°");

    s_lbl_lean = lv_label_create(s_page_tel);
    lv_obj_set_pos(s_lbl_lean, 76, 176);
    lv_obj_set_width(s_lbl_lean, 88);
    lv_obj_set_style_text_align(s_lbl_lean, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_lbl_lean, &font_hk_16, 0);
    lv_obj_set_style_text_color(s_lbl_lean, lv_color_hex(0xFFFFFF), 0);
    lv_label_set_text(s_lbl_lean, "直立 0°");

    s_lbl_lean_max_r = lv_label_create(s_page_tel);
    lv_obj_set_pos(s_lbl_lean_max_r, 160, 178);
    lv_obj_set_width(s_lbl_lean_max_r, 66);
    lv_obj_set_style_text_align(s_lbl_lean_max_r, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(s_lbl_lean_max_r, &font_hk_16, 0);
    lv_obj_set_style_text_color(s_lbl_lean_max_r, lv_color_hex(0x34D399), 0);
    lv_label_set_text(s_lbl_lean_max_r, "右最 0°");

    /* Transparent Touch Overlay above Gauge+SC77+Degrees: Short Tap = Reset Max, Long Press = Zero IMU */
    lv_obj_t *lean_hit = lv_obj_create(s_page_tel);
    lv_obj_set_pos(lean_hit, 0, 18);
    lv_obj_set_size(lean_hit, LCD_W, 198);
    lv_obj_remove_flag(lean_hit, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_border_width(lean_hit, 0, 0);
    lv_obj_set_style_bg_opa(lean_hit, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(lean_hit, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(lean_hit, on_lean_click, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(lean_hit, on_lean_long_press, LV_EVENT_LONG_PRESSED, NULL);

    /* One-Row Bottom Strip (y = 222..258, x = 24..216): Battery/USB (tap->Map) + Day/Night Theme + Brightness */
    s_btn_batt = lv_button_create(s_page_tel);
    lv_obj_set_pos(s_btn_batt, 24, 222);
    lv_obj_set_size(s_btn_batt, 72, 36);
    style_clean_box(s_btn_batt, 0x111827);
    lv_obj_set_style_radius(s_btn_batt, 10, 0);
    lv_obj_set_style_border_width(s_btn_batt, 1, 0);
    lv_obj_set_style_border_color(s_btn_batt, lv_color_hex(0x374151), 0);
    lv_obj_add_event_cb(s_btn_batt, on_back_click, LV_EVENT_CLICKED, NULL);

    s_lbl_tel_batt = lv_label_create(s_btn_batt);
    lv_obj_set_pos(s_lbl_tel_batt, 0, 3);
    lv_obj_set_width(s_lbl_tel_batt, 70);
    lv_obj_set_style_text_align(s_lbl_tel_batt, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_lbl_tel_batt, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_lbl_tel_batt, lv_color_hex(0x38BDF8), 0);
    lv_label_set_text(s_lbl_tel_batt, "USB");

    s_lbl_tel_volt = lv_label_create(s_btn_batt);
    lv_obj_set_pos(s_lbl_tel_volt, 0, 18);
    lv_obj_set_width(s_lbl_tel_volt, 70);
    lv_obj_set_style_text_align(s_lbl_tel_volt, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_lbl_tel_volt, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_lbl_tel_volt, lv_color_hex(0x9CA3AF), 0);
    lv_label_set_text(s_lbl_tel_volt, "0.00V");

    s_btn_theme = lv_button_create(s_page_tel);
    lv_obj_set_pos(s_btn_theme, 100, 222);
    lv_obj_set_size(s_btn_theme, 56, 36);
    lv_obj_set_style_radius(s_btn_theme, 10, 0);
    lv_obj_set_style_border_width(s_btn_theme, 1, 0);
    lv_obj_set_style_border_color(s_btn_theme, lv_color_hex(0xF59E0B), 0);
    lv_obj_set_style_bg_color(s_btn_theme, lv_color_hex(0xFEF3C7), 0);
    lv_obj_add_event_cb(s_btn_theme, on_theme_toggle, LV_EVENT_CLICKED, NULL);
    s_lbl_tel_theme = lv_label_create(s_btn_theme);
    lv_obj_set_style_text_font(s_lbl_tel_theme, &font_hk_16, 0);
    lv_obj_set_style_text_color(s_lbl_tel_theme, lv_color_hex(0x92400E), 0);
    lv_label_set_text(s_lbl_tel_theme, "日間");
    lv_obj_center(s_lbl_tel_theme);

    s_btn_bri = lv_button_create(s_page_tel);
    lv_obj_set_pos(s_btn_bri, 160, 222);
    lv_obj_set_size(s_btn_bri, 56, 36);
    lv_obj_set_style_radius(s_btn_bri, 10, 0);
    lv_obj_set_style_border_width(s_btn_bri, 1, 0);
    lv_obj_set_style_border_color(s_btn_bri, lv_color_hex(0x334155), 0);
    lv_obj_set_style_bg_color(s_btn_bri, lv_color_hex(0x1E293B), 0);
    lv_obj_add_event_cb(s_btn_bri, on_bri_click, LV_EVENT_CLICKED, NULL);
    s_lbl_tel_bri = lv_label_create(s_btn_bri);
    lv_obj_set_style_text_font(s_lbl_tel_bri, &font_hk_16, 0);
    lv_label_set_text(s_lbl_tel_bri, "亮100%");
    lv_obj_center(s_lbl_tel_bri);
}

void ui_nav_update(const nav_state_t *st, uint8_t brightness_pct, bool touch_locked, bool light_mode)
{
    if (!st) return;
    s_touch_locked = touch_locked;

    static int8_t s_applied_light = -1;
    if (s_applied_light != (int8_t)light_mode) {
        s_applied_light = (int8_t)light_mode;
        apply_theme(light_mode);
    }

    /* 1. Distance & Speed (Traditional Chinese units) */
    char buf[64];
    if (st->dist_m >= 1000) {
        snprintf(buf, sizeof(buf), "%.1f公里", (double)st->dist_m / 1000.0);
    } else {
        snprintf(buf, sizeof(buf), "%u 米", st->dist_m);
    }
    lv_label_set_text(s_lbl_dist, buf);

    snprintf(buf, sizeof(buf), "%u", st->speed_kmh);
    lv_label_set_text(s_lbl_speed, buf);

    update_turn_arrow(st->turn_icon);

    /* 2. Top-bar Battery % */
    if (!st->pmu.ok) {
        lv_label_set_text(s_lbl_batt_top, "PMU?");
        lv_obj_set_style_text_color(s_lbl_batt_top, lv_color_hex(light_mode ? 0x64748B : 0x9CA3AF), 0);
    } else if (!st->pmu.bat_present) {
        lv_label_set_text(s_lbl_batt_top, "USB");
        lv_obj_set_style_text_color(s_lbl_batt_top, lv_color_hex(light_mode ? 0x0284C7 : 0x38BDF8), 0);
    } else {
        if (st->pmu.is_charging) {
            snprintf(buf, sizeof(buf), "%u%%+", st->pmu.percent);
            lv_obj_set_style_text_color(s_lbl_batt_top, lv_color_hex(light_mode ? 0x0284C7 : 0x38BDF8), 0);
        } else {
            snprintf(buf, sizeof(buf), "%u%%", st->pmu.percent);
            uint32_t col = (st->pmu.percent <= 15) ? (light_mode ? 0xDC2626 : 0xEF4444) :
                           (st->pmu.percent <= 40) ? (light_mode ? 0xD97706 : 0xFACC15) :
                                                     (light_mode ? 0x16A34A : 0x4ADE80);
            lv_obj_set_style_text_color(s_lbl_batt_top, lv_color_hex(col), 0);
        }
        lv_label_set_text(s_lbl_batt_top, buf);
    }

    /* 3. Dynamic Floating Lane Pill (dist <= 250m & lanes >= 2) */
    uint8_t lc = st->lane_count;
    if (lc > UI_MAX_LANES_SHOW) lc = UI_MAX_LANES_SHOW;
    bool lanes_visible = st->nav_active && (lc >= 2) && (st->dist_m <= 250);

    if (lanes_visible) {
        int slot_w = (lc >= 5) ? 38 : 42;
        int pad_x = 10;
        int pill_w = lc * slot_w + pad_x * 2;
        int start_x = (LCD_W - pill_w) / 2;
        lv_obj_set_pos(s_float_lane_box, start_x, FLOAT_LANE_Y);
        lv_obj_set_size(s_float_lane_box, pill_w, FLOAT_LANE_H);
        lv_obj_remove_flag(s_float_lane_box, LV_OBJ_FLAG_HIDDEN);

        for (int i = 0; i < UI_MAX_LANES_SHOW - 1; i++) {
            if (i < lc - 1) {
                int dx = pad_x + (i + 1) * slot_w;
                s_lane_div_pts[i][0] = (lv_point_precise_t){dx, 7};
                s_lane_div_pts[i][1] = (lv_point_precise_t){dx, FLOAT_LANE_H - 7};
                lv_line_set_points(s_lane_dividers[i], s_lane_div_pts[i], 2);
                lv_obj_remove_flag(s_lane_dividers[i], LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(s_lane_dividers[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
        for (int i = 0; i < UI_MAX_LANES_SHOW; i++) {
            if (i < lc) {
                int cx = pad_x + i * slot_w + slot_w / 2;
                draw_floating_lane_arrow(i, cx, st->lanes[i], light_mode);
            } else {
                lv_obj_add_flag(s_lane_lines[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
    } else {
        lv_obj_add_flag(s_float_lane_box, LV_OBJ_FLAG_HIDDEN);
    }

    int32_t rider_y = lanes_visible ? MAP_RIDER_Y_HIGH : MAP_RIDER_Y_LOW;
    update_rider_geometry(rider_y);

    /* 4. Vector Map + Unified IMU/GPS Heading Rotation around (120, rider_y) */
    static const float px_per_m[3] = {1.15f, 0.72f, 0.42f};
    static const char *zoom_txt[3] = {"100米", "200米", "500米"};
    float scale = px_per_m[s_zoom_idx % 3];
    lv_label_set_text(s_lbl_zoom, zoom_txt[s_zoom_idx % 3]);

    float h_rad = st->fused_heading_deg * ((float)M_PI / 180.0f);
    float cos_h = cosf(h_rad);
    float sin_h = sinf(h_rad);

    /* Rotate Compass Needle at (28, 18) */
    float n_dx = -sin_h * 9.0f;
    float n_dy = -cos_h * 9.0f;
    s_compass_n_pts[0] = (lv_point_precise_t){28, 18};
    s_compass_n_pts[1] = (lv_point_precise_t){28 + (int32_t)lroundf(n_dx), 18 + (int32_t)lroundf(n_dy)};
    s_compass_s_pts[0] = (lv_point_precise_t){28, 18};
    s_compass_s_pts[1] = (lv_point_precise_t){28 - (int32_t)lroundf(n_dx), 18 - (int32_t)lroundf(n_dy)};
    lv_line_set_points(s_compass_n_line, s_compass_n_pts, 2);
    lv_line_set_points(s_compass_s_line, s_compass_s_pts, 2);

    /* Transform North-Up (east_m, north_m) route points into Heading-Up pixels */
    uint8_t pt_cnt = st->point_count;
    if (pt_cnt > NAV_MAX_ROUTE_PTS) pt_cnt = NAV_MAX_ROUTE_PTS;
    for (uint8_t i = 0; i < pt_cnt; i++) {
        float east = (float)st->pts[i][0];
        float north = (float)st->pts[i][1];
        float rx = east * cos_h - north * sin_h;
        float ry = east * sin_h + north * cos_h;
        s_route_pts[i].x = MAP_RIDER_X + (int32_t)lroundf(rx * scale);
        s_route_pts[i].y = rider_y - (int32_t)lroundf(ry * scale);
    }
    if (pt_cnt >= 2) {
        lv_line_set_points(s_route_glow, s_route_pts, pt_cnt);
        lv_line_set_points(s_route_core, s_route_pts, pt_cnt);
        lv_obj_remove_flag(s_route_glow, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_route_core, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_route_glow, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_route_core, LV_OBJ_FLAG_HIDDEN);
    }

    /* Pivot intersection: Demo uses pts[1] / roundabout center; BLE interpolates st->dist_m along polyline */
    int32_t piv_x = MAP_RIDER_X;
    int32_t piv_y = rider_y - 56;
    if (st->demo_mode) {
        if (st->turn_icon == TURN_ROUNDABOUT && pt_cnt >= 8) {
            piv_x = (s_route_pts[1].x + s_route_pts[pt_cnt - 2].x) / 2;
            piv_y = (s_route_pts[1].y + s_route_pts[pt_cnt - 2].y) / 2;
        } else if (pt_cnt >= 2) {
            piv_x = s_route_pts[1].x;
            piv_y = s_route_pts[1].y;
        }
    } else if (pt_cnt >= 2) {
        float target_m = (float)st->dist_m;
        float cum_m = hypotf((float)st->pts[1][0], (float)st->pts[1][1]);
        float piv_e = (float)st->pts[pt_cnt - 1][0];
        float piv_n = (float)st->pts[pt_cnt - 1][1];
        if (target_m <= cum_m || pt_cnt == 2) {
            piv_e = (float)st->pts[1][0];
            piv_n = (float)st->pts[1][1];
        } else {
            for (uint8_t i = 1; i + 1 < pt_cnt; i++) {
                float dx = (float)st->pts[i + 1][0] - (float)st->pts[i][0];
                float dy = (float)st->pts[i + 1][1] - (float)st->pts[i][1];
                float seg = hypotf(dx, dy);
                if (cum_m + seg >= target_m && seg > 0.5f) {
                    float t = (target_m - cum_m) / seg;
                    piv_e = (float)st->pts[i][0] + dx * t;
                    piv_n = (float)st->pts[i][1] + dy * t;
                    break;
                }
                cum_m += seg;
            }
        }
        float rx = piv_e * cos_h - piv_n * sin_h;
        float ry = piv_e * sin_h + piv_n * cos_h;
        piv_x = MAP_RIDER_X + (int32_t)lroundf(rx * scale);
        piv_y = rider_y - (int32_t)lroundf(ry * scale);
    }

    bool show_branches = st->demo_mode || st->nav_active;
    for (int i = 0; i < UI_MAX_BRANCHES; i++) {
        if (show_branches && i < st->branch_count) {
            float rel_deg = (float)st->branch_bearings[i] - st->fused_heading_deg;
            float rad = rel_deg * ((float)M_PI / 180.0f);
            int32_t bx = piv_x + (int32_t)lroundf(sinf(rad) * 140.0f);
            int32_t by = piv_y - (int32_t)lroundf(cosf(rad) * 140.0f);
            s_branch_pts[i][0] = (lv_point_precise_t){piv_x, piv_y};
            s_branch_pts[i][1] = (lv_point_precise_t){bx, by};
            lv_line_set_points(s_branch_lines[i], s_branch_pts[i], 2);
            lv_obj_remove_flag(s_branch_lines[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_branch_lines[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (st->turn_icon == TURN_ROUNDABOUT) {
        lv_obj_set_pos(s_roundabout_circle, piv_x - 30, piv_y - 30);
        lv_obj_remove_flag(s_roundabout_circle, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_roundabout_circle, LV_OBJ_FLAG_HIDDEN);
    }

    /* Speed Camera Alert */
    if (st->cam_alert) {
        snprintf(buf, sizeof(buf), "快相 %u", st->cam_limit_kmh);
        lv_label_set_text(s_lbl_cam, buf);
        lv_obj_remove_flag(s_cam_badge, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_cam_border, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_cam_badge, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_cam_border, LV_OBJ_FLAG_HIDDEN);
    }

    /* 5. Clean Centered Bottom Bar */
    lv_label_set_text(s_lbl_road, st->road_name[0] ? st->road_name : "準備出發");
    const char *mode_tag = touch_locked ? "鎖定" : (st->ble_connected ? "藍牙" : "示範");
    if (st->nav_active) {
        snprintf(buf, sizeof(buf), "%s · 剩%u分 · %02u:%02u", mode_tag, st->eta_min, st->hour, st->minute);
    } else {
        snprintf(buf, sizeof(buf), "%s · 待命中 · %02u:%02u", mode_tag, st->hour, st->minute);
    }
    lv_label_set_text(s_lbl_status, buf);

    /* 6. Telemetry Page: 4x Hero CBR1000RR SC77 + Single-Row Degrees + One-Row Footer */
    int lean_i = (int)lroundf(st->imu.lean_deg);
    if (lean_i < -45) lean_i = -45;
    if (lean_i > 45) lean_i = 45;
    lv_arc_set_value(s_lean_arc, lean_i);

    int abs_lean = lean_i < 0 ? -lean_i : lean_i;
    uint32_t arc_col = (abs_lean >= 38) ? (light_mode ? 0xDC2626 : 0xEF4444) :
                       (abs_lean >= 30) ? (light_mode ? 0xEA580C : 0xFB923C) :
                                          (light_mode ? 0xD97706 : 0xFACC15);
    lv_obj_set_style_arc_color(s_lean_arc, lv_color_hex(arc_col), LV_PART_INDICATOR);

    lv_image_set_rotation(s_moto_img, lean_i * 10);

    uint64_t now_ms = (uint64_t)(esp_timer_get_time() / 1000ULL);
    if (now_ms < s_zero_toast_until_ms) {
        lv_obj_set_style_text_color(s_lbl_lean, lv_color_hex(light_mode ? 0x0284C7 : 0x38BDF8), 0);
        lv_label_set_text(s_lbl_lean, "已歸零");
    } else {
        lv_obj_set_style_text_color(s_lbl_lean, lv_color_hex(light_mode ? 0x0F172A : 0xFFFFFF), 0);
        if (!st->imu.ok) {
            lv_label_set_text(s_lbl_lean, "IMU --");
        } else if (lean_i < 0) {
            snprintf(buf, sizeof(buf), "左傾 %d°", -lean_i);
            lv_label_set_text(s_lbl_lean, buf);
        } else if (lean_i > 0) {
            snprintf(buf, sizeof(buf), "右傾 %d°", lean_i);
            lv_label_set_text(s_lbl_lean, buf);
        } else {
            lv_label_set_text(s_lbl_lean, "直立 0°");
        }
    }

    snprintf(buf, sizeof(buf), "左最 %d°", (int)lroundf(st->imu.max_left_deg));
    lv_label_set_text(s_lbl_lean_max_l, buf);
    snprintf(buf, sizeof(buf), "右最 %d°", (int)lroundf(st->imu.max_right_deg));
    lv_label_set_text(s_lbl_lean_max_r, buf);

    if (!st->pmu.ok) {
        lv_label_set_text(s_lbl_tel_batt, "--%");
        lv_obj_set_style_text_color(s_lbl_tel_batt, lv_color_hex(light_mode ? 0x64748B : 0x9CA3AF), 0);
        lv_label_set_text(s_lbl_tel_volt, "0.00V");
    } else if (!st->pmu.bat_present) {
        lv_label_set_text(s_lbl_tel_batt, "USB");
        lv_obj_set_style_text_color(s_lbl_tel_batt, lv_color_hex(light_mode ? 0x0284C7 : 0x38BDF8), 0);
        snprintf(buf, sizeof(buf), "%.2fV", (double)st->pmu.vbus_mv / 1000.0);
        lv_label_set_text(s_lbl_tel_volt, buf);
    } else {
        if (st->pmu.is_charging) {
            snprintf(buf, sizeof(buf), "%u%%+", st->pmu.percent);
            lv_obj_set_style_text_color(s_lbl_tel_batt, lv_color_hex(light_mode ? 0x0284C7 : 0x38BDF8), 0);
        } else {
            snprintf(buf, sizeof(buf), "%u%%", st->pmu.percent);
            uint32_t col = (st->pmu.percent <= 15) ? (light_mode ? 0xDC2626 : 0xEF4444) :
                                                     (light_mode ? 0x16A34A : 0x4ADE80);
            lv_obj_set_style_text_color(s_lbl_tel_batt, lv_color_hex(col), 0);
        }
        lv_label_set_text(s_lbl_tel_batt, buf);
        snprintf(buf, sizeof(buf), "%.2fV", (double)st->pmu.bat_mv / 1000.0);
        lv_label_set_text(s_lbl_tel_volt, buf);
    }

    snprintf(buf, sizeof(buf), "亮%u%%", brightness_pct);
    lv_label_set_text(s_lbl_tel_bri, buf);
}

void ui_nav_notify_zeroed(void)
{
    s_zero_toast_until_ms = (uint64_t)(esp_timer_get_time() / 1000ULL) + 1400ULL;
}

void ui_nav_set_page(ui_page_t page)
{
    s_page = page;
    if (page == UI_PAGE_NAV) {
        lv_obj_remove_flag(s_page_nav, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_page_tel, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_page_nav, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_page_tel, LV_OBJ_FLAG_HIDDEN);
    }
}

ui_page_t ui_nav_get_page(void)
{
    return s_page;
}

void ui_nav_cycle_zoom(void)
{
    s_zoom_idx = (uint8_t)((s_zoom_idx + 1) % 3);
}

ui_action_t ui_nav_pop_action(void)
{
    ui_action_t act = s_pending_action;
    s_pending_action = UI_ACTION_NONE;
    return act;
}
