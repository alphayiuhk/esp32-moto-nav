#include "nav_ble.h"

#include <math.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_att.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char *TAG = "nav_ble";

/* Service UUID: A0B1C2D3-E4F5-4A5B-8C9D-0E1F2A3B4C5D */
static const ble_uuid128_t gatt_svc_uuid =
    BLE_UUID128_INIT(0x5d, 0x4c, 0x3b, 0x2a, 0x1f, 0x0e, 0x9d, 0x8c,
                     0x5b, 0x4a, 0xf5, 0xe4, 0xd3, 0xc2, 0xb1, 0xa0);

/* Char 1: NavRealtime ...4C5E */
static const ble_uuid128_t gatt_chr_realtime_uuid =
    BLE_UUID128_INIT(0x5e, 0x4c, 0x3b, 0x2a, 0x1f, 0x0e, 0x9d, 0x8c,
                     0x5b, 0x4a, 0xf5, 0xe4, 0xd3, 0xc2, 0xb1, 0xa0);

/* Char 2: RouteGeometry ...4C5F */
static const ble_uuid128_t gatt_chr_geom_uuid =
    BLE_UUID128_INIT(0x5f, 0x4c, 0x3b, 0x2a, 0x1f, 0x0e, 0x9d, 0x8c,
                     0x5b, 0x4a, 0xf5, 0xe4, 0xd3, 0xc2, 0xb1, 0xa0);

/* Char 3: NavText ...4C60 */
static const ble_uuid128_t gatt_chr_text_uuid =
    BLE_UUID128_INIT(0x60, 0x4c, 0x3b, 0x2a, 0x1f, 0x0e, 0x9d, 0x8c,
                     0x5b, 0x4a, 0xf5, 0xe4, 0xd3, 0xc2, 0xb1, 0xa0);

/* Char 4: BatteryStatus ...4C61 */
static const ble_uuid128_t gatt_chr_batt_uuid =
    BLE_UUID128_INIT(0x61, 0x4c, 0x3b, 0x2a, 0x1f, 0x0e, 0x9d, 0x8c,
                     0x5b, 0x4a, 0xf5, 0xe4, 0xd3, 0xc2, 0xb1, 0xa0);

static SemaphoreHandle_t s_state_mux = NULL;
static nav_state_t s_state;

static uint8_t s_own_addr_type = 0;
static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_batt_val_handle = 0;
static bool s_batt_notify_en = false;
static uint32_t s_last_batt_notify_ms = 0;
static bool s_heading_init = false;

static float wrap_deg360(float deg)
{
    while (deg >= 360.0f) deg -= 360.0f;
    while (deg < 0.0f) deg += 360.0f;
    return deg;
}

static bool compute_route_forward_heading_deg(const nav_state_t *st, float *out_deg)
{
    if (!st || !out_deg || st->point_count == 0) {
        return false;
    }
    uint8_t cnt = (st->point_count > NAV_MAX_ROUTE_PTS) ? NAV_MAX_ROUTE_PTS : st->point_count;
    float target_e = (float)st->pts[cnt - 1][0];
    float target_n = (float)st->pts[cnt - 1][1];
    uint8_t start_i = (cnt >= 2) ? 1 : 0;
    for (uint8_t i = start_i; i < cnt; i++) {
        float e = (float)st->pts[i][0];
        float n = (float)st->pts[i][1];
        if (hypotf(e, n) >= 10.0f) {
            target_e = e;
            target_n = n;
            break;
        }
    }
    if (hypotf(target_e, target_n) < 2.0f) {
        return false;
    }
    *out_deg = wrap_deg360(atan2f(target_e, target_n) * (180.0f / (float)M_PI));
    return true;
}

static void start_advertising(void);

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static void load_demo_scene(uint8_t scene_idx)
{
    s_state.demo_mode = true;
    s_state.nav_active = true;
    s_state.hour = 22;
    s_state.minute = 53;

    if (scene_idx == 0) {
        /* Multi-lane right turn onto Nathan Rd */
        s_state.turn_icon = TURN_RIGHT;
        s_state.speed_kmh = 54;
        s_state.dist_m = 180;
        s_state.eta_min = 12;
        s_state.cam_alert = false;
        s_state.cam_limit_kmh = 0;
        s_state.cam_dist_m = 0;
        snprintf(s_state.road_name, sizeof(s_state.road_name), "彌敦道");

        s_state.lane_count = 3;
        s_state.lanes[0] = LANE_DIR_STRAIGHT;
        s_state.lanes[1] = LANE_DIR_STRAIGHT;
        s_state.lanes[2] = LANE_VALID_BIT | LANE_DIR_RIGHT;

        s_state.point_count = 4;
        s_state.pts[0][0] = 0;   s_state.pts[0][1] = -20;
        s_state.pts[1][0] = 0;   s_state.pts[1][1] = 85;
        s_state.pts[2][0] = 85;  s_state.pts[2][1] = 85;
        s_state.pts[3][0] = 180; s_state.pts[3][1] = 85;

        s_state.branch_count = 3;
        s_state.branch_bearings[0] = 0;
        s_state.branch_bearings[1] = -90;
        s_state.branch_bearings[2] = 90;
    } else if (scene_idx == 1) {
        /* Single-lane inner street -> floating lane pill hides automatically */
        s_state.turn_icon = TURN_RIGHT;
        s_state.speed_kmh = 28;
        s_state.dist_m = 50;
        s_state.eta_min = 4;
        s_state.cam_alert = false;
        s_state.cam_limit_kmh = 0;
        s_state.cam_dist_m = 0;
        snprintf(s_state.road_name, sizeof(s_state.road_name), "江西街");

        s_state.lane_count = 0;

        s_state.point_count = 4;
        s_state.pts[0][0] = 0;  s_state.pts[0][1] = -15;
        s_state.pts[1][0] = 0;  s_state.pts[1][1] = 40;
        s_state.pts[2][0] = 28; s_state.pts[2][1] = 40;
        s_state.pts[3][0] = 32; s_state.pts[3][1] = 110;

        s_state.branch_count = 3;
        s_state.branch_bearings[0] = 0;
        s_state.branch_bearings[1] = 95;
        s_state.branch_bearings[2] = -170;
    } else if (scene_idx == 2) {
        /* Cross-Harbour Tunnel 4 lanes + Speed Camera 70 */
        s_state.turn_icon = TURN_SLIGHT_RIGHT;
        s_state.speed_kmh = 68;
        s_state.dist_m = 220;
        s_state.eta_min = 9;
        s_state.cam_alert = true;
        s_state.cam_limit_kmh = 70;
        s_state.cam_dist_m = 190;
        snprintf(s_state.road_name, sizeof(s_state.road_name), "紅磡海底隧道");

        s_state.lane_count = 4;
        s_state.lanes[0] = LANE_DIR_STRAIGHT;
        s_state.lanes[1] = LANE_DIR_STRAIGHT;
        s_state.lanes[2] = LANE_VALID_BIT | LANE_DIR_SLIGHT_RIGHT;
        s_state.lanes[3] = LANE_VALID_BIT | LANE_DIR_SLIGHT_RIGHT;

        s_state.point_count = 5;
        s_state.pts[0][0] = 0;   s_state.pts[0][1] = -20;
        s_state.pts[1][0] = 0;   s_state.pts[1][1] = 55;
        s_state.pts[2][0] = 28;  s_state.pts[2][1] = 110;
        s_state.pts[3][0] = 75;  s_state.pts[3][1] = 165;
        s_state.pts[4][0] = 130; s_state.pts[4][1] = 210;

        s_state.branch_count = 2;
        s_state.branch_bearings[0] = 0;
        s_state.branch_bearings[1] = 35;
    } else {
        /* Princess Margaret Rd Roundabout Exit 2 */
        s_state.turn_icon = TURN_ROUNDABOUT;
        s_state.speed_kmh = 36;
        s_state.dist_m = 110;
        s_state.eta_min = 6;
        s_state.cam_alert = false;
        s_state.cam_limit_kmh = 0;
        s_state.cam_dist_m = 0;
        snprintf(s_state.road_name, sizeof(s_state.road_name), "公主道 2號出口");

        s_state.lane_count = 3;
        s_state.lanes[0] = LANE_DIR_LEFT;
        s_state.lanes[1] = LANE_VALID_BIT | LANE_DIR_STRAIGHT;
        s_state.lanes[2] = LANE_DIR_SLIGHT_RIGHT;

        s_state.point_count = 9;
        s_state.pts[0][0] = 0;   s_state.pts[0][1] = -20;
        s_state.pts[1][0] = 0;   s_state.pts[1][1] = 55;
        s_state.pts[2][0] = -18; s_state.pts[2][1] = 60;
        s_state.pts[3][0] = -30; s_state.pts[3][1] = 72;
        s_state.pts[4][0] = -35; s_state.pts[4][1] = 90;
        s_state.pts[5][0] = -30; s_state.pts[5][1] = 108;
        s_state.pts[6][0] = -18; s_state.pts[6][1] = 120;
        s_state.pts[7][0] = 0;   s_state.pts[7][1] = 125;
        s_state.pts[8][0] = 0;   s_state.pts[8][1] = 195;

        s_state.branch_count = 4;
        s_state.branch_bearings[0] = 0;
        s_state.branch_bearings[1] = 90;
        s_state.branch_bearings[2] = -90;
        s_state.branch_bearings[3] = 180;
    }
}

static void build_battery_pkt(ble_battery_status_pkt_t *pkt)
{
    pkt->percent = s_state.pmu.percent;
    pkt->bat_mv = s_state.pmu.bat_mv;
    pkt->flags = 0;
    if (s_state.pmu.is_charging) pkt->flags |= 0x01;
    if (s_state.pmu.vbus_good)   pkt->flags |= 0x02;
    if (s_state.pmu.bat_present) pkt->flags |= 0x04;
    int lean = (int)s_state.imu.lean_deg;
    if (lean > 127) lean = 127;
    if (lean < -127) lean = -127;
    pkt->lean_deg = (int8_t)lean;
}

static int gatt_chr_access_cb(uint16_t conn_handle, uint16_t attr_handle,
                              struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;

    const ble_uuid_t *uuid = ctxt->chr->uuid;

    if (ble_uuid_cmp(uuid, &gatt_chr_realtime_uuid.u) == 0 &&
        ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        ble_nav_realtime_pkt_t pkt;
        uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
        if (len < sizeof(pkt)) {
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        if (ble_hs_mbuf_to_flat(ctxt->om, &pkt, sizeof(pkt), NULL) != 0) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        if (pkt.magic != 0x4D) {
            return BLE_ATT_ERR_UNLIKELY;
        }

        if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(20)) == pdTRUE) {
            s_state.demo_mode = false;
            s_state.last_ble_rx_ms = now_ms();
            s_state.nav_active = (pkt.flags & NAV_FLAG_ACTIVE) != 0;
            s_state.cam_alert = (pkt.flags & NAV_FLAG_CAM_ALERT) != 0;
            s_state.turn_icon = pkt.turn_icon;
            s_state.speed_kmh = pkt.speed_kmh;
            s_state.dist_m = pkt.dist_m;
            s_state.eta_min = pkt.eta_min;
            s_state.heading_deg = pkt.heading_deg;
            if (!s_heading_init && pkt.heading_deg >= 0) {
                s_state.fused_heading_deg = wrap_deg360((float)pkt.heading_deg);
                s_heading_init = true;
            }
            s_state.cam_limit_kmh = pkt.cam_limit_kmh;
            s_state.cam_dist_m = pkt.cam_dist_m;
            s_state.lane_count = (pkt.lane_count > NAV_MAX_LANES) ? NAV_MAX_LANES : pkt.lane_count;
            memcpy(s_state.lanes, pkt.lanes, NAV_MAX_LANES);
            s_state.hour = pkt.hour;
            s_state.minute = pkt.minute;
            xSemaphoreGive(s_state_mux);
        }
        return 0;
    }

    if (ble_uuid_cmp(uuid, &gatt_chr_geom_uuid.u) == 0 &&
        ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        ble_route_geom_pkt_t pkt;
        uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
        if (len < 2 || len > sizeof(pkt)) {
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        memset(&pkt, 0, sizeof(pkt));
        if (ble_hs_mbuf_to_flat(ctxt->om, &pkt, len, NULL) != 0) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(20)) == pdTRUE) {
            s_state.demo_mode = false;
            s_state.last_ble_rx_ms = now_ms();
            s_state.point_count = (pkt.point_count > NAV_MAX_ROUTE_PTS) ? NAV_MAX_ROUTE_PTS : pkt.point_count;
            s_state.branch_count = (pkt.branch_count > NAV_MAX_BRANCHES) ? NAV_MAX_BRANCHES : pkt.branch_count;
            memcpy(s_state.pts, pkt.pts, sizeof(s_state.pts));
            memcpy(s_state.branch_bearings, pkt.branch_bearings, sizeof(s_state.branch_bearings));
            if (!s_heading_init) {
                float route_hdg = 0.0f;
                if (compute_route_forward_heading_deg(&s_state, &route_hdg)) {
                    s_state.fused_heading_deg = route_hdg;
                }
            }
            xSemaphoreGive(s_state_mux);
        }
        return 0;
    }

    if (ble_uuid_cmp(uuid, &gatt_chr_text_uuid.u) == 0 &&
        ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        char buf[NAV_ROAD_MAX_LEN] = {0};
        uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
        if (len >= sizeof(buf)) {
            len = sizeof(buf) - 1;
        }
        if (ble_hs_mbuf_to_flat(ctxt->om, buf, len, NULL) != 0) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        buf[len] = '\0';
        if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(20)) == pdTRUE) {
            snprintf(s_state.road_name, sizeof(s_state.road_name), "%s", buf);
            xSemaphoreGive(s_state_mux);
        }
        return 0;
    }

    if (ble_uuid_cmp(uuid, &gatt_chr_batt_uuid.u) == 0 &&
        ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        ble_battery_status_pkt_t pkt;
        if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(20)) == pdTRUE) {
            build_battery_pkt(&pkt);
            xSemaphoreGive(s_state_mux);
        } else {
            memset(&pkt, 0, sizeof(pkt));
        }
        int rc = os_mbuf_append(ctxt->om, &pkt, sizeof(pkt));
        return (rc == 0) ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }

    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_svc_def gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &gatt_svc_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            {
                .uuid = &gatt_chr_realtime_uuid.u,
                .access_cb = gatt_chr_access_cb,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                .uuid = &gatt_chr_geom_uuid.u,
                .access_cb = gatt_chr_access_cb,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                .uuid = &gatt_chr_text_uuid.u,
                .access_cb = gatt_chr_access_cb,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                .uuid = &gatt_chr_batt_uuid.u,
                .access_cb = gatt_chr_access_cb,
                .val_handle = &s_batt_val_handle,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
            },
            {0},
        },
    },
    {0},
};

static int gap_event_cb(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            s_conn_handle = event->connect.conn_handle;
            ESP_LOGI(TAG, "iPhone connected (handle=%d)", s_conn_handle);
            if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(20)) == pdTRUE) {
                s_state.ble_connected = true;
                s_heading_init = false;
                xSemaphoreGive(s_state_mux);
            }
        } else {
            ESP_LOGW(TAG, "Connect failed status=%d", event->connect.status);
            start_advertising();
        }
        break;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "iPhone disconnected (reason=%d)", event->disconnect.reason);
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        s_batt_notify_en = false;
        if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(20)) == pdTRUE) {
            s_state.ble_connected = false;
            s_state.demo_mode = true;
            s_state.fused_heading_deg = 0.0f;
            s_heading_init = false;
            xSemaphoreGive(s_state_mux);
        }
        start_advertising();
        break;

    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_batt_val_handle) {
            s_batt_notify_en = (event->subscribe.cur_notify != 0);
            ESP_LOGI(TAG, "Battery notify=%d", s_batt_notify_en);
        }
        break;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        start_advertising();
        break;

    default:
        break;
    }
    return 0;
}

static void start_advertising(void)
{
    struct ble_hs_adv_fields fields;
    memset(&fields, 0, sizeof(fields));

    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.tx_pwr_lvl_is_present = 1;
    fields.tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO;

    const char *name = ble_svc_gap_device_name();
    fields.name = (uint8_t *)name;
    fields.name_len = strlen(name);
    fields.name_is_complete = 1;

    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "adv_set_fields failed rc=%d", rc);
        return;
    }

    struct ble_hs_adv_fields rsp_fields;
    memset(&rsp_fields, 0, sizeof(rsp_fields));
    rsp_fields.uuids128 = (ble_uuid128_t *)&gatt_svc_uuid;
    rsp_fields.num_uuids128 = 1;
    rsp_fields.uuids128_is_complete = 1;
    rc = ble_gap_adv_rsp_set_fields(&rsp_fields);
    if (rc != 0) {
        ESP_LOGW(TAG, "adv_rsp_set_fields rc=%d", rc);
    }

    struct ble_gap_adv_params adv_params;
    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;

    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &adv_params, gap_event_cb, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "adv_start failed rc=%d", rc);
    } else {
        ESP_LOGI(TAG, "Advertising as %s", name);
    }
}

static void on_sync_cb(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc != 0) {
        ESP_LOGE(TAG, "ensure_addr failed rc=%d", rc);
        return;
    }
    rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "infer_auto failed rc=%d", rc);
        return;
    }
    start_advertising();
}

static void on_reset_cb(int reason)
{
    ESP_LOGW(TAG, "NimBLE reset reason=%d", reason);
}

static void nimble_host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t nav_ble_init(void)
{
    s_state_mux = xSemaphoreCreateMutex();
    if (!s_state_mux) {
        return ESP_ERR_NO_MEM;
    }
    memset(&s_state, 0, sizeof(s_state));
    load_demo_scene(0);

    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed: %s", esp_err_to_name(err));
        return err;
    }

    ble_hs_cfg.reset_cb = on_reset_cb;
    ble_hs_cfg.sync_cb = on_sync_cb;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_att_set_preferred_mtu(256);

    ble_svc_gap_init();
    ble_svc_gatt_init();

    int rc = ble_svc_gap_device_name_set("MotoNav-S3");
    if (rc != 0) {
        ESP_LOGW(TAG, "device_name_set rc=%d", rc);
    }

    rc = ble_gatts_count_cfg(gatt_svcs);
    if (rc != 0) return ESP_FAIL;

    rc = ble_gatts_add_svcs(gatt_svcs);
    if (rc != 0) return ESP_FAIL;

    nimble_port_freertos_init(nimble_host_task);
    ESP_LOGI(TAG, "NimBLE GATT server initialized");
    return ESP_OK;
}

void nav_state_get_snapshot(nav_state_t *out)
{
    if (!out || !s_state_mux) return;
    if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(20)) == pdTRUE) {
        *out = s_state;
        xSemaphoreGive(s_state_mux);
    }
}

void nav_state_update_sensors(const pmu_telemetry_t *pmu, const imu_telemetry_t *imu, float dt_sec)
{
    if (!s_state_mux) return;

    ble_battery_status_pkt_t pkt;
    bool should_notify = false;
    uint32_t t = now_ms();

    if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(20)) == pdTRUE) {
        if (pmu) s_state.pmu = *pmu;
        if (imu) {
            s_state.imu = *imu;
            /* Always-forward map: disable IMU yaw integration so engine/bar vibration never spins the map */
            if (s_state.demo_mode) {
                s_state.fused_heading_deg = 0.0f;
            } else if (s_state.ble_connected) {
                if (s_state.speed_kmh >= 8 && s_state.heading_deg >= 0) {
                    float target = wrap_deg360((float)s_state.heading_deg);
                    if (!s_heading_init) {
                        s_state.fused_heading_deg = target;
                        s_heading_init = true;
                    } else {
                        float diff = target - s_state.fused_heading_deg;
                        while (diff > 180.0f) diff -= 360.0f;
                        while (diff < -180.0f) diff += 360.0f;
                        float step_alpha = (dt_sec > 0.0f && dt_sec < 0.25f) ? fminf(0.25f, 3.0f * dt_sec) : 0.10f;
                        s_state.fused_heading_deg = wrap_deg360(s_state.fused_heading_deg + diff * step_alpha);
                    }
                } else if (!s_heading_init) {
                    float route_hdg = 0.0f;
                    if (compute_route_forward_heading_deg(&s_state, &route_hdg)) {
                        s_state.fused_heading_deg = route_hdg;
                    }
                }
            }
        }
        if (s_state.ble_connected && s_batt_notify_en &&
            (t - s_last_batt_notify_ms >= 2000)) {
            build_battery_pkt(&pkt);
            should_notify = true;
            s_last_batt_notify_ms = t;
        }
        xSemaphoreGive(s_state_mux);
    }

    if (should_notify && s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        struct os_mbuf *om = ble_hs_mbuf_from_flat(&pkt, sizeof(pkt));
        if (om) {
            ble_gatts_notify_custom(s_conn_handle, s_batt_val_handle, om);
        }
    }
}

void nav_demo_tick(uint32_t t_ms)
{
    static uint32_t s_last_step_ms = 0;
    static uint8_t s_scene = 0;

    if (!s_state_mux) return;
    if (t_ms - s_last_step_ms < 250) return;
    s_last_step_ms = t_ms;

    if (xSemaphoreTake(s_state_mux, pdMS_TO_TICKS(20)) == pdTRUE) {
        if (!s_state.ble_connected) {
            s_state.demo_mode = true;
            if (s_state.dist_m > 16) {
                s_state.dist_m -= 6;
                /* Scroll North-Up route downward gently when approaching intersection */
                for (uint8_t i = 0; i < s_state.point_count; i++) {
                    s_state.pts[i][1] -= 3;
                }
            } else {
                s_scene = (uint8_t)((s_scene + 1) % 4);
                load_demo_scene(s_scene);
            }
        }
        xSemaphoreGive(s_state_mux);
    }
}
