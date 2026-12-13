#include "ui_nav.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "lvgl.h"

#define LCD_W 240
#define LCD_H 284

#define MAP_Y0       52
#define MAP_H        166
#define MAP_RIDER_X  120
#define MAP_RIDER_Y  126 /* relative inside map_cont (52 + 126 = 178 on screen) */

#define UI_MAX_LANES_SHOW 6
#define UI_MAX_BRANCHES   6

static ui_page_t s_page = UI_PAGE_NAV;
static uint8_t s_zoom_idx = 1; /* 0:100m, 1:200m, 2:500m */
static bool s_touch_locked = false;
static volatile ui_action_t s_pending_action = UI_ACTION_NONE;

/* Root pages */
static lv_obj_t *s_page_nav = NULL;
static lv_obj_t *s_page_tel = NULL;

/* Nav Top Bar */
static lv_obj_t *s_top_bar = NULL;
static lv_obj_t *s_turn_line = NULL;
static lv_point_precise_t s_turn_pts[6];
static lv_obj_t *s_lbl_dist = NULL;
static lv_obj_t *s_lbl_speed = NULL;
static lv_obj_t *s_lbl_batt_top = NULL;

/* Nav Middle Map */
static lv_obj_t *s_map_cont = NULL;
static lv_obj_t *s_ring_circle = NULL;
static lv_obj_t *s_roundabout_circle = NULL;
static lv_obj_t *s_branch_lines[UI_MAX_BRANCHES];
static lv_point_precise_t s_branch_pts[UI_MAX_BRANCHES][2];
static lv_obj_t *s_route_glow = NULL;
static lv_obj_t *s_route_core = NULL;
static lv_point_precise_t s_route_pts[NAV_MAX_ROUTE_PTS];
static lv_obj_t *s_rider_tri = NULL;
static lv_point_precise_t s_rider_pts[4] = {
    {MAP_RIDER_X, MAP_RIDER_Y - 12},
    {MAP_RIDER_X - 9, MAP_RIDER_Y + 9},
    {MAP_RIDER_X + 9, MAP_RIDER_Y + 9},
    {MAP_RIDER_X, MAP_RIDER_Y - 12},
};
static lv_obj_t *s_lbl_zoom = NULL;
static lv_obj_t *s_cam_badge = NULL;
static lv_obj_t *s_lbl_cam = NULL;
static lv_obj_t *s_cam_border = NULL;

/* Nav Bottom Bar + Lanes */
static lv_obj_t *s_bot_bar = NULL;
static lv_obj_t *s_lane_pills[UI_MAX_LANES_SHOW];
static lv_obj_t *s_lane_lines[UI_MAX_LANES_SHOW][3];
static lv_point_precise_t s_lane_pts[UI_MAX_LANES_SHOW][3][3];
static lv_obj_t *s_lbl_road = NULL;
static lv_obj_t *s_lbl_status = NULL;

/* Telemetry & Battery Page */
static lv_obj_t *s_lean_arc = NULL;
static lv_obj_t *s_lbl_lean = NULL;
static lv_obj_t *s_lbl_lean_max = NULL;
static lv_obj_t *s_lbl_tel_batt = NULL;
static lv_obj_t *s_lbl_tel_volt = NULL;
static lv_obj_t *s_lbl_tel_state = NULL;
static lv_obj_t *s_lbl_tel_bri = NULL;
static lv_obj_t *s_lbl_tel_lock = NULL;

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
static void on_bri_click(lv_event_t *e) { (void)e; post_action(UI_ACTION_CYCLE_BRIGHTNESS); }
static void on_pwr_click(lv_event_t *e) { (void)e; post_action(UI_ACTION_POWER_OFF); }
static void on_back_click(lv_event_t *e) { (void)e; post_action(UI_ACTION_TOGGLE_PAGE); }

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
    int cnt = 3;
    switch (turn_icon) {
    case TURN_RIGHT:
    case TURN_SHARP_RIGHT:
        s_turn_pts[0] = (lv_point_precise_t){14, 38};
        s_turn_pts[1] = (lv_point_precise_t){14, 14};
        s_turn_pts[2] = (lv_point_precise_t){38, 14};
        s_turn_pts[3] = (lv_point_precise_t){30, 7};
        s_turn_pts[4] = (lv_point_precise_t){38, 14};
        s_turn_pts[5] = (lv_point_precise_t){30, 21};
        cnt = 6;
        break;
    case TURN_LEFT:
    case TURN_SHARP_LEFT:
        s_turn_pts[0] = (lv_point_precise_t){34, 38};
        s_turn_pts[1] = (lv_point_precise_t){34, 14};
        s_turn_pts[2] = (lv_point_precise_t){10, 14};
        s_turn_pts[3] = (lv_point_precise_t){18, 7};
        s_turn_pts[4] = (lv_point_precise_t){10, 14};
        s_turn_pts[5] = (lv_point_precise_t){18, 21};
        cnt = 6;
        break;
    case TURN_SLIGHT_RIGHT:
    case TURN_FORK:
        s_turn_pts[0] = (lv_point_precise_t){16, 38};
        s_turn_pts[1] = (lv_point_precise_t){16, 24};
        s_turn_pts[2] = (lv_point_precise_t){34, 8};
        s_turn_pts[3] = (lv_point_precise_t){23, 8};
        s_turn_pts[4] = (lv_point_precise_t){34, 8};
        s_turn_pts[5] = (lv_point_precise_t){34, 19};
        cnt = 6;
        break;
    case TURN_SLIGHT_LEFT:
        s_turn_pts[0] = (lv_point_precise_t){32, 38};
        s_turn_pts[1] = (lv_point_precise_t){32, 24};
        s_turn_pts[2] = (lv_point_precise_t){14, 8};
        s_turn_pts[3] = (lv_point_precise_t){25, 8};
        s_turn_pts[4] = (lv_point_precise_t){14, 8};
        s_turn_pts[5] = (lv_point_precise_t){14, 19};
        cnt = 6;
        break;
    case TURN_UTURN:
        s_turn_pts[0] = (lv_point_precise_t){34, 38};
        s_turn_pts[1] = (lv_point_precise_t){34, 12};
        s_turn_pts[2] = (lv_point_precise_t){16, 12};
        s_turn_pts[3] = (lv_point_precise_t){16, 32};
        s_turn_pts[4] = (lv_point_precise_t){10, 24};
        s_turn_pts[5] = (lv_point_precise_t){22, 24};
        cnt = 6;
        break;
    default: /* STRAIGHT / ROUNDABOUT / ARRIVE */
        s_turn_pts[0] = (lv_point_precise_t){24, 40};
        s_turn_pts[1] = (lv_point_precise_t){24, 8};
        s_turn_pts[2] = (lv_point_precise_t){15, 17};
        s_turn_pts[3] = (lv_point_precise_t){24, 8};
        s_turn_pts[4] = (lv_point_precise_t){33, 17};
        cnt = 5;
        break;
    }
    lv_line_set_points(s_turn_line, s_turn_pts, cnt);
}

static void draw_lane_glyphs(int idx, uint8_t lane_mask, int pill_w)
{
    bool valid = (lane_mask & LANE_VALID_BIT) != 0;
    lv_color_t fg = valid ? lv_color_hex(0x4ADE80) : lv_color_hex(0x6B7280);
    lv_color_t bg = valid ? lv_color_hex(0x052E16) : lv_color_hex(0x111827);
    lv_color_t bd = valid ? lv_color_hex(0x22C55E) : lv_color_hex(0x1F2937);

    lv_obj_set_style_bg_color(s_lane_pills[idx], bg, 0);
    lv_obj_set_style_border_color(s_lane_pills[idx], bd, 0);

    int cx = pill_w / 2;
    int cy = 16;

    for (int k = 0; k < 3; k++) {
        lv_obj_add_flag(s_lane_lines[idx][k], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_line_color(s_lane_lines[idx][k], fg, 0);
    }

    int slot = 0;
    if ((lane_mask & LANE_DIR_STRAIGHT) && slot < 3) {
        s_lane_pts[idx][slot][0] = (lv_point_precise_t){cx, cy + 10};
        s_lane_pts[idx][slot][1] = (lv_point_precise_t){cx, cy - 10};
        s_lane_pts[idx][slot][2] = (lv_point_precise_t){cx - 4, cy - 5};
        lv_line_set_points(s_lane_lines[idx][slot], s_lane_pts[idx][slot], 3);
        lv_obj_remove_flag(s_lane_lines[idx][slot], LV_OBJ_FLAG_HIDDEN);
        slot++;
    }
    if ((lane_mask & (LANE_DIR_RIGHT | LANE_DIR_SLIGHT_RIGHT)) && slot < 3) {
        s_lane_pts[idx][slot][0] = (lv_point_precise_t){cx, cy + 9};
        s_lane_pts[idx][slot][1] = (lv_point_precise_t){cx, cy};
        s_lane_pts[idx][slot][2] = (lv_point_precise_t){cx + 9, cy - 5};
        lv_line_set_points(s_lane_lines[idx][slot], s_lane_pts[idx][slot], 3);
        lv_obj_remove_flag(s_lane_lines[idx][slot], LV_OBJ_FLAG_HIDDEN);
        slot++;
    }
    if ((lane_mask & (LANE_DIR_LEFT | LANE_DIR_SLIGHT_LEFT)) && slot < 3) {
        s_lane_pts[idx][slot][0] = (lv_point_precise_t){cx, cy + 9};
        s_lane_pts[idx][slot][1] = (lv_point_precise_t){cx, cy};
        s_lane_pts[idx][slot][2] = (lv_point_precise_t){cx - 9, cy - 5};
        lv_line_set_points(s_lane_lines[idx][slot], s_lane_pts[idx][slot], 3);
        lv_obj_remove_flag(s_lane_lines[idx][slot], LV_OBJ_FLAG_HIDDEN);
        slot++;
    }
    if ((lane_mask & LANE_DIR_UTURN) && slot < 3) {
        s_lane_pts[idx][slot][0] = (lv_point_precise_t){cx + 4, cy + 9};
        s_lane_pts[idx][slot][1] = (lv_point_precise_t){cx + 4, cy - 6};
        s_lane_pts[idx][slot][2] = (lv_point_precise_t){cx - 5, cy - 6};
        lv_line_set_points(s_lane_lines[idx][slot], s_lane_pts[idx][slot], 3);
        lv_obj_remove_flag(s_lane_lines[idx][slot], LV_OBJ_FLAG_HIDDEN);
    }
}

void ui_nav_init(void)
{
    lv_obj_t *scr = lv_screen_active();
    style_clean_box(scr, 0x000000);

    /* ==================== PAGE 1: NAVIGATION ==================== */
    s_page_nav = lv_obj_create(scr);
    lv_obj_set_size(s_page_nav, LCD_W, LCD_H);
    style_clean_box(s_page_nav, 0x000000);

    /* Middle Map Container (added first so top/bottom bars clip cleanly over route lines) */
    s_map_cont = lv_obj_create(s_page_nav);
    lv_obj_set_pos(s_map_cont, 0, MAP_Y0);
    lv_obj_set_size(s_map_cont, LCD_W, MAP_H);
    style_clean_box(s_map_cont, 0x000000);
    lv_obj_add_flag(s_map_cont, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_map_cont, on_map_click, LV_EVENT_CLICKED, NULL);

    /* Subtle range ring around rider */
    s_ring_circle = lv_obj_create(s_map_cont);
    lv_obj_set_size(s_ring_circle, 112, 112);
    lv_obj_set_pos(s_ring_circle, MAP_RIDER_X - 56, MAP_RIDER_Y - 56);
    lv_obj_remove_flag(s_ring_circle, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(s_ring_circle, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(s_ring_circle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_ring_circle, 1, 0);
    lv_obj_set_style_border_color(s_ring_circle, lv_color_hex(0x1E293B), 0);

    /* Roundabout ring (shown only for TURN_ROUNDABOUT) */
    s_roundabout_circle = lv_obj_create(s_map_cont);
    lv_obj_set_size(s_roundabout_circle, 60, 60);
    lv_obj_set_pos(s_roundabout_circle, MAP_RIDER_X - 30, 32);
    lv_obj_remove_flag(s_roundabout_circle, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(s_roundabout_circle, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_roundabout_circle, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_roundabout_circle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_roundabout_circle, 10, 0);
    lv_obj_set_style_border_color(s_roundabout_circle, lv_color_hex(0x374151), 0);
    lv_obj_add_flag(s_roundabout_circle, LV_OBJ_FLAG_HIDDEN);

    /* Branch / cross-road vector lines */
    for (int i = 0; i < UI_MAX_BRANCHES; i++) {
        s_branch_lines[i] = lv_line_create(s_map_cont);
        lv_obj_set_style_line_width(s_branch_lines[i], 10, 0);
        lv_obj_set_style_line_color(s_branch_lines[i], lv_color_hex(0x374151), 0);
        lv_obj_set_style_line_rounded(s_branch_lines[i], true, 0);
        lv_obj_add_flag(s_branch_lines[i], LV_OBJ_FLAG_HIDDEN);
    }

    /* Route glow + crisp core */
    s_route_glow = lv_line_create(s_map_cont);
    lv_obj_set_style_line_width(s_route_glow, 9, 0);
    lv_obj_set_style_line_color(s_route_glow, lv_color_hex(0x16A34A), 0);
    lv_obj_set_style_line_rounded(s_route_glow, true, 0);

    s_route_core = lv_line_create(s_map_cont);
    lv_obj_set_style_line_width(s_route_core, 3, 0);
    lv_obj_set_style_line_color(s_route_core, lv_color_hex(0x86EFAC), 0);
    lv_obj_set_style_line_rounded(s_route_core, true, 0);

    /* Rider position triangle */
    s_rider_tri = lv_line_create(s_map_cont);
    lv_obj_set_style_line_width(s_rider_tri, 4, 0);
    lv_obj_set_style_line_color(s_rider_tri, lv_color_hex(0xFACC15), 0);
    lv_obj_set_style_line_rounded(s_rider_tri, true, 0);
    lv_line_set_points(s_rider_tri, s_rider_pts, 4);

    /* Zoom Pill */
    lv_obj_t *zoom_pill = lv_obj_create(s_map_cont);
    lv_obj_set_size(zoom_pill, 52, 22);
    lv_obj_set_pos(zoom_pill, 8, MAP_H - 28);
    style_clean_box(zoom_pill, 0x111827);
    lv_obj_set_style_radius(zoom_pill, 4, 0);
    lv_obj_set_style_border_width(zoom_pill, 1, 0);
    lv_obj_set_style_border_color(zoom_pill, lv_color_hex(0x374151), 0);
    lv_obj_remove_flag(zoom_pill, LV_OBJ_FLAG_CLICKABLE);
    s_lbl_zoom = lv_label_create(zoom_pill);
    lv_obj_set_style_text_font(s_lbl_zoom, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_lbl_zoom, lv_color_hex(0xD1D5DB), 0);
    lv_label_set_text(s_lbl_zoom, "200m");
    lv_obj_center(s_lbl_zoom);

    /* Speed Camera Badge */
    s_cam_badge = lv_obj_create(s_map_cont);
    lv_obj_set_size(s_cam_badge, 86, 26);
    lv_obj_set_pos(s_cam_badge, LCD_W - 94, 6);
    style_clean_box(s_cam_badge, 0xDC2626);
    lv_obj_set_style_radius(s_cam_badge, 6, 0);
    lv_obj_set_style_border_width(s_cam_badge, 1, 0);
    lv_obj_set_style_border_color(s_cam_badge, lv_color_hex(0xFECACA), 0);
    lv_obj_add_flag(s_cam_badge, LV_OBJ_FLAG_HIDDEN);
    s_lbl_cam = lv_label_create(s_cam_badge);
    lv_obj_set_style_text_font(s_lbl_cam, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_lbl_cam, lv_color_hex(0xFFFFFF), 0);
    lv_label_set_text(s_lbl_cam, "CAM 70");
    lv_obj_center(s_lbl_cam);

    /* TOP BAR (0..52) */
    s_top_bar = lv_obj_create(s_page_nav);
    lv_obj_set_pos(s_top_bar, 0, 0);
    lv_obj_set_size(s_top_bar, LCD_W, MAP_Y0);
    style_clean_box(s_top_bar, 0x0B0F14);
    lv_obj_set_style_border_side(s_top_bar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(s_top_bar, 1, 0);
    lv_obj_set_style_border_color(s_top_bar, lv_color_hex(0x1F2937), 0);
    lv_obj_add_flag(s_top_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_top_bar, on_top_click, LV_EVENT_CLICKED, NULL);

    s_turn_line = lv_line_create(s_top_bar);
    lv_obj_set_style_line_width(s_turn_line, 5, 0);
    lv_obj_set_style_line_color(s_turn_line, lv_color_hex(0x22C55E), 0);
    lv_obj_set_style_line_rounded(s_turn_line, true, 0);

    s_lbl_dist = lv_label_create(s_top_bar);
    lv_obj_set_pos(s_lbl_dist, 50, 12);
    lv_obj_set_style_text_font(s_lbl_dist, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_lbl_dist, lv_color_hex(0xFFFFFF), 0);
    lv_label_set_text(s_lbl_dist, "180 m");

    s_lbl_speed = lv_label_create(s_top_bar);
    lv_obj_set_pos(s_lbl_speed, 140, 6);
    lv_obj_set_width(s_lbl_speed, 46);
    lv_obj_set_style_text_align(s_lbl_speed, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(s_lbl_speed, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_lbl_speed, lv_color_hex(0x38BDF8), 0);
    lv_label_set_text(s_lbl_speed, "54");

    lv_obj_t *lbl_kmh = lv_label_create(s_top_bar);
    lv_obj_set_pos(lbl_kmh, 140, 29);
    lv_obj_set_width(lbl_kmh, 46);
    lv_obj_set_style_text_align(lbl_kmh, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(lbl_kmh, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(lbl_kmh, lv_color_hex(0x9CA3AF), 0);
    lv_label_set_text(lbl_kmh, "km/h");

    /* Top-right live Battery % readout */
    s_lbl_batt_top = lv_label_create(s_top_bar);
    lv_obj_set_pos(s_lbl_batt_top, 188, 15);
    lv_obj_set_width(s_lbl_batt_top, 46);
    lv_obj_set_style_text_align(s_lbl_batt_top, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(s_lbl_batt_top, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_lbl_batt_top, lv_color_hex(0x4ADE80), 0);
    lv_label_set_text(s_lbl_batt_top, "USB");

    /* BOTTOM BAR (218..284) */
    s_bot_bar = lv_obj_create(s_page_nav);
    lv_obj_set_pos(s_bot_bar, 0, MAP_Y0 + MAP_H);
    lv_obj_set_size(s_bot_bar, LCD_W, LCD_H - (MAP_Y0 + MAP_H));
    style_clean_box(s_bot_bar, 0x0B0F14);
    lv_obj_set_style_border_side(s_bot_bar, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(s_bot_bar, 1, 0);
    lv_obj_set_style_border_color(s_bot_bar, lv_color_hex(0x1F2937), 0);
    lv_obj_add_flag(s_bot_bar, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_bot_bar, on_bot_click, LV_EVENT_CLICKED, NULL);

    for (int i = 0; i < UI_MAX_LANES_SHOW; i++) {
        s_lane_pills[i] = lv_obj_create(s_bot_bar);
        style_clean_box(s_lane_pills[i], 0x111827);
        lv_obj_set_style_radius(s_lane_pills[i], 6, 0);
        lv_obj_set_style_border_width(s_lane_pills[i], 1, 0);
        lv_obj_remove_flag(s_lane_pills[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(s_lane_pills[i], LV_OBJ_FLAG_HIDDEN);

        for (int k = 0; k < 3; k++) {
            s_lane_lines[i][k] = lv_line_create(s_lane_pills[i]);
            lv_obj_set_style_line_width(s_lane_lines[i][k], 3, 0);
            lv_obj_set_style_line_rounded(s_lane_lines[i][k], true, 0);
        }
    }

    s_lbl_road = lv_label_create(s_bot_bar);
    lv_obj_set_pos(s_lbl_road, 8, 44);
    lv_obj_set_width(s_lbl_road, 146);
    lv_label_set_long_mode(s_lbl_road, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(s_lbl_road, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_lbl_road, lv_color_hex(0xF3F4F6), 0);
    lv_label_set_text(s_lbl_road, "Nathan Rd");

    s_lbl_status = lv_label_create(s_bot_bar);
    lv_obj_set_pos(s_lbl_status, 154, 46);
    lv_obj_set_width(s_lbl_status, 80);
    lv_obj_set_style_text_align(s_lbl_status, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(s_lbl_status, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_lbl_status, lv_color_hex(0x9CA3AF), 0);
    lv_label_set_text(s_lbl_status, "DEMO 13:30");

    /* Red alert frame (overlay across full 240x284) */
    s_cam_border = lv_obj_create(s_page_nav);
    lv_obj_set_size(s_cam_border, LCD_W, LCD_H);
    lv_obj_remove_flag(s_cam_border, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(s_cam_border, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_cam_border, 4, 0);
    lv_obj_set_style_border_color(s_cam_border, lv_color_hex(0xEF4444), 0);
    lv_obj_add_flag(s_cam_border, LV_OBJ_FLAG_HIDDEN);

    /* ==================== PAGE 2: TELEMETRY + BATTERY ==================== */
    s_page_tel = lv_obj_create(scr);
    lv_obj_set_size(s_page_tel, LCD_W, LCD_H);
    style_clean_box(s_page_tel, 0x05070A);
    lv_obj_add_flag(s_page_tel, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *lbl_tel_hdr = lv_label_create(s_page_tel);
    lv_obj_set_pos(lbl_tel_hdr, 12, 10);
    lv_obj_set_style_text_font(lbl_tel_hdr, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(lbl_tel_hdr, lv_color_hex(0x38BDF8), 0);
    lv_label_set_text(lbl_tel_hdr, "IMU + BATTERY");

    lv_obj_t *btn_back = lv_button_create(s_page_tel);
    lv_obj_set_pos(btn_back, 168, 6);
    lv_obj_set_size(btn_back, 62, 26);
    lv_obj_set_style_bg_color(btn_back, lv_color_hex(0x1F2937), 0);
    lv_obj_add_event_cb(btn_back, on_back_click, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_back = lv_label_create(btn_back);
    lv_obj_set_style_text_font(lbl_back, &lv_font_montserrat_12, 0);
    lv_label_set_text(lbl_back, "MAP");
    lv_obj_center(lbl_back);

    /* Lean Angle Arc */
    s_lean_arc = lv_arc_create(s_page_tel);
    lv_obj_set_size(s_lean_arc, 140, 140);
    lv_obj_set_pos(s_lean_arc, 50, 36);
    lv_arc_set_bg_angles(s_lean_arc, 180, 360);
    lv_arc_set_range(s_lean_arc, -45, 45);
    lv_arc_set_mode(s_lean_arc, LV_ARC_MODE_SYMMETRICAL);
    lv_arc_set_value(s_lean_arc, 0);
    lv_obj_remove_style(s_lean_arc, NULL, LV_PART_KNOB);
    lv_obj_set_style_arc_width(s_lean_arc, 12, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_lean_arc, lv_color_hex(0x1F2937), LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_lean_arc, 12, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_lean_arc, lv_color_hex(0xFACC15), LV_PART_INDICATOR);
    lv_obj_add_event_cb(s_lean_arc, on_lean_click, LV_EVENT_CLICKED, NULL);

    s_lbl_lean = lv_label_create(s_page_tel);
    lv_obj_set_pos(s_lbl_lean, 50, 82);
    lv_obj_set_width(s_lbl_lean, 140);
    lv_obj_set_style_text_align(s_lbl_lean, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_lbl_lean, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_lbl_lean, lv_color_hex(0xFFFFFF), 0);
    lv_label_set_text(s_lbl_lean, "0 deg");

    s_lbl_lean_max = lv_label_create(s_page_tel);
    lv_obj_set_pos(s_lbl_lean_max, 12, 118);
    lv_obj_set_width(s_lbl_lean_max, 216);
    lv_obj_set_style_text_align(s_lbl_lean_max, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s_lbl_lean_max, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_lbl_lean_max, lv_color_hex(0x34D399), 0);
    lv_label_set_text(s_lbl_lean_max, "Max L:0  R:0 (tap rst)");

    /* Battery Panel Card */
    lv_obj_t *batt_card = lv_obj_create(s_page_tel);
    lv_obj_set_pos(batt_card, 10, 144);
    lv_obj_set_size(batt_card, 220, 86);
    style_clean_box(batt_card, 0x111827);
    lv_obj_set_style_radius(batt_card, 10, 0);
    lv_obj_set_style_border_width(batt_card, 1, 0);
    lv_obj_set_style_border_color(batt_card, lv_color_hex(0x374151), 0);

    s_lbl_tel_batt = lv_label_create(batt_card);
    lv_obj_set_pos(s_lbl_tel_batt, 12, 10);
    lv_obj_set_style_text_font(s_lbl_tel_batt, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(s_lbl_tel_batt, lv_color_hex(0x4ADE80), 0);
    lv_label_set_text(s_lbl_tel_batt, "--%");

    s_lbl_tel_volt = lv_label_create(batt_card);
    lv_obj_set_pos(s_lbl_tel_volt, 118, 16);
    lv_obj_set_width(s_lbl_tel_volt, 90);
    lv_obj_set_style_text_align(s_lbl_tel_volt, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_font(s_lbl_tel_volt, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_lbl_tel_volt, lv_color_hex(0xF3F4F6), 0);
    lv_label_set_text(s_lbl_tel_volt, "0.00V");

    s_lbl_tel_state = lv_label_create(batt_card);
    lv_obj_set_pos(s_lbl_tel_state, 12, 54);
    lv_obj_set_width(s_lbl_tel_state, 196);
    lv_obj_set_style_text_font(s_lbl_tel_state, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_lbl_tel_state, lv_color_hex(0x9CA3AF), 0);
    lv_label_set_text(s_lbl_tel_state, "AXP2101: Checking...");

    /* Bottom Action Buttons (Brightness + Power Off) */
    lv_obj_t *btn_bri = lv_button_create(s_page_tel);
    lv_obj_set_pos(btn_bri, 10, 238);
    lv_obj_set_size(btn_bri, 112, 36);
    lv_obj_set_style_bg_color(btn_bri, lv_color_hex(0x1E293B), 0);
    lv_obj_add_event_cb(btn_bri, on_bri_click, LV_EVENT_CLICKED, NULL);
    s_lbl_tel_bri = lv_label_create(btn_bri);
    lv_obj_set_style_text_font(s_lbl_tel_bri, &lv_font_montserrat_14, 0);
    lv_label_set_text(s_lbl_tel_bri, "BRI 100%");
    lv_obj_center(s_lbl_tel_bri);

    lv_obj_t *btn_pwr = lv_button_create(s_page_tel);
    lv_obj_set_pos(btn_pwr, 130, 238);
    lv_obj_set_size(btn_pwr, 100, 36);
    lv_obj_set_style_bg_color(btn_pwr, lv_color_hex(0x7F1D1D), 0);
    lv_obj_add_event_cb(btn_pwr, on_pwr_click, LV_EVENT_CLICKED, NULL);
    s_lbl_tel_lock = lv_label_create(btn_pwr);
    lv_obj_set_style_text_font(s_lbl_tel_lock, &lv_font_montserrat_14, 0);
    lv_label_set_text(s_lbl_tel_lock, "PWR OFF");
    lv_obj_center(s_lbl_tel_lock);
}

void ui_nav_update(const nav_state_t *st, uint8_t brightness_pct, bool touch_locked)
{
    if (!st) return;
    s_touch_locked = touch_locked;

    /* 1. Distance & Speed */
    char buf[48];
    if (st->dist_m >= 1000) {
        snprintf(buf, sizeof(buf), "%.1fkm", (double)st->dist_m / 1000.0);
    } else {
        snprintf(buf, sizeof(buf), "%u m", st->dist_m);
    }
    lv_label_set_text(s_lbl_dist, buf);

    snprintf(buf, sizeof(buf), "%u", st->speed_kmh);
    lv_label_set_text(s_lbl_speed, buf);

    update_turn_arrow(st->turn_icon);

    /* 2. Top-bar Battery % */
    if (!st->pmu.ok) {
        lv_label_set_text(s_lbl_batt_top, "PMU?");
        lv_obj_set_style_text_color(s_lbl_batt_top, lv_color_hex(0x9CA3AF), 0);
    } else if (!st->pmu.bat_present) {
        lv_label_set_text(s_lbl_batt_top, "USB");
        lv_obj_set_style_text_color(s_lbl_batt_top, lv_color_hex(0x38BDF8), 0);
    } else {
        if (st->pmu.is_charging) {
            snprintf(buf, sizeof(buf), "%u%%+", st->pmu.percent);
            lv_obj_set_style_text_color(s_lbl_batt_top, lv_color_hex(0x38BDF8), 0);
        } else {
            snprintf(buf, sizeof(buf), "%u%%", st->pmu.percent);
            uint32_t col = (st->pmu.percent <= 15) ? 0xEF4444 :
                           (st->pmu.percent <= 40) ? 0xFACC15 : 0x4ADE80;
            lv_obj_set_style_text_color(s_lbl_batt_top, lv_color_hex(col), 0);
        }
        lv_label_set_text(s_lbl_batt_top, buf);
    }

    /* 3. Vector Map & Intersections */
    static const float px_per_m[3] = {1.15f, 0.72f, 0.42f};
    static const char *zoom_txt[3] = {"100m", "200m", "500m"};
    float scale = px_per_m[s_zoom_idx % 3];
    lv_label_set_text(s_lbl_zoom, zoom_txt[s_zoom_idx % 3]);

    uint8_t pt_cnt = st->point_count;
    if (pt_cnt > NAV_MAX_ROUTE_PTS) pt_cnt = NAV_MAX_ROUTE_PTS;
    for (uint8_t i = 0; i < pt_cnt; i++) {
        int32_t sx = MAP_RIDER_X + (int32_t)lroundf((float)st->pts[i][0] * scale);
        int32_t sy = MAP_RIDER_Y - (int32_t)lroundf((float)st->pts[i][1] * scale);
        s_route_pts[i].x = sx;
        s_route_pts[i].y = sy;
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

    /* Pivot intersection at route pt[1] (or ahead of rider) */
    int32_t piv_x = MAP_RIDER_X;
    int32_t piv_y = (pt_cnt >= 2) ? s_route_pts[1].y : (MAP_RIDER_Y - 56);
    if (pt_cnt >= 2) piv_x = s_route_pts[1].x;

    for (int i = 0; i < UI_MAX_BRANCHES; i++) {
        if (i < st->branch_count) {
            float rad = ((float)st->branch_bearings[i]) * ((float)M_PI / 180.0f);
            int32_t bx = piv_x + (int32_t)lroundf(sinf(rad) * 110.0f);
            int32_t by = piv_y - (int32_t)lroundf(cosf(rad) * 110.0f);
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
        snprintf(buf, sizeof(buf), "CAM %u", st->cam_limit_kmh);
        lv_label_set_text(s_lbl_cam, buf);
        lv_obj_remove_flag(s_cam_badge, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_cam_border, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_cam_badge, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_cam_border, LV_OBJ_FLAG_HIDDEN);
    }

    /* 4. Lane Guidance Bar */
    uint8_t lc = st->lane_count;
    if (lc > UI_MAX_LANES_SHOW) lc = UI_MAX_LANES_SHOW;
    if (lc > 0) {
        int gap = 6;
        int pill_w = (lc <= 4) ? 44 : 33;
        int total_w = lc * pill_w + (lc - 1) * gap;
        int start_x = (LCD_W - total_w) / 2;
        for (int i = 0; i < UI_MAX_LANES_SHOW; i++) {
            if (i < lc) {
                lv_obj_set_size(s_lane_pills[i], pill_w, 32);
                lv_obj_set_pos(s_lane_pills[i], start_x + i * (pill_w + gap), 6);
                draw_lane_glyphs(i, st->lanes[i], pill_w);
                lv_obj_remove_flag(s_lane_pills[i], LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(s_lane_pills[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
    } else {
        for (int i = 0; i < UI_MAX_LANES_SHOW; i++) {
            lv_obj_add_flag(s_lane_pills[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    lv_label_set_text(s_lbl_road, st->road_name[0] ? st->road_name : "Ready");
    const char *mode_tag = st->ble_connected ? "BLE" : "DEMO";
    if (touch_locked) {
        snprintf(buf, sizeof(buf), "LCK %02u:%02u", st->hour, st->minute);
    } else {
        snprintf(buf, sizeof(buf), "%s %02u:%02u", mode_tag, st->hour, st->minute);
    }
    lv_label_set_text(s_lbl_status, buf);

    /* 5. Telemetry & Battery Page */
    int lean_i = (int)lroundf(st->imu.lean_deg);
    if (lean_i < -45) lean_i = -45;
    if (lean_i > 45) lean_i = 45;
    lv_arc_set_value(s_lean_arc, lean_i);

    if (!st->imu.ok) {
        lv_label_set_text(s_lbl_lean, "IMU --");
    } else if (lean_i < 0) {
        snprintf(buf, sizeof(buf), "L %d deg", -lean_i);
        lv_label_set_text(s_lbl_lean, buf);
    } else if (lean_i > 0) {
        snprintf(buf, sizeof(buf), "R %d deg", lean_i);
        lv_label_set_text(s_lbl_lean, buf);
    } else {
        lv_label_set_text(s_lbl_lean, "0 deg");
    }

    snprintf(buf, sizeof(buf), "Max L:%d  R:%d (tap rst)",
             (int)lroundf(st->imu.max_left_deg),
             (int)lroundf(st->imu.max_right_deg));
    lv_label_set_text(s_lbl_lean_max, buf);

    if (!st->pmu.ok) {
        lv_label_set_text(s_lbl_tel_batt, "--%");
        lv_label_set_text(s_lbl_tel_volt, "0.00V");
        lv_label_set_text(s_lbl_tel_state, "AXP2101 offline");
    } else if (!st->pmu.bat_present) {
        lv_label_set_text(s_lbl_tel_batt, "USB");
        lv_obj_set_style_text_color(s_lbl_tel_batt, lv_color_hex(0x38BDF8), 0);
        snprintf(buf, sizeof(buf), "%.2fV", (double)st->pmu.vbus_mv / 1000.0);
        lv_label_set_text(s_lbl_tel_volt, buf);
        lv_label_set_text(s_lbl_tel_state, "No LiPo battery connected");
    } else {
        snprintf(buf, sizeof(buf), "%u%%", st->pmu.percent);
        lv_label_set_text(s_lbl_tel_batt, buf);
        uint32_t col = st->pmu.is_charging ? 0x38BDF8 :
                       (st->pmu.percent <= 15) ? 0xEF4444 : 0x4ADE80;
        lv_obj_set_style_text_color(s_lbl_tel_batt, lv_color_hex(col), 0);

        snprintf(buf, sizeof(buf), "%.2fV", (double)st->pmu.bat_mv / 1000.0);
        lv_label_set_text(s_lbl_tel_volt, buf);

        if (st->pmu.charge_done) {
            lv_label_set_text(s_lbl_tel_state, "Battery Full (USB)");
        } else if (st->pmu.is_charging) {
            lv_label_set_text(s_lbl_tel_state, "Charging (300mA LiPo)");
        } else {
            lv_label_set_text(s_lbl_tel_state, "Discharging on Battery");
        }
    }

    snprintf(buf, sizeof(buf), "BRI %u%%", brightness_pct);
    lv_label_set_text(s_lbl_tel_bri, buf);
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
