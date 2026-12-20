/******************************************************************************
 * File:        Functions.c
 * Author:      Mauricio Chacin
 *		        Gianluca D'Altorio
 *		        Andrei Prodan
 * Description:
 * Contains the main supporting functions for the wearable health monitoring
 * system. Handles temperature and heart rate sensor readings, EMA filtering,
 * and signal processing.
 *
 * Provides OLED display management functions, including bitmap conversion,
 * numerical reading display, and alert notifications. It also evaluates
 * physiological measurements against predefined thresholds to identify
 * abnormal readings.
 *
 * Implements Bluetooth Low Energy communication using the NimBLE stack,
 * including GATT service configuration, device advertising, connection
 * management, notifications, and sensor data transmission.
 *
 * Function descriptions are in Drivers.h.
 *
 ******************************************************************************/
#include "driver/i2c_master.h"
#include "Drivers.h"
#include "esp_err.h"
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include "esp_log.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

// BLE connection state
static const char *TAG = "Functions";

static uint8_t      ble_addr_type;
static uint16_t     sensor_chr_handle = 0;
static uint16_t     client_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static bool         notifications_enabled = false;

static uint8_t      latest_payload[BLE_PAYLOAD_MAX] = "0";
static uint16_t     latest_payload_len = 1;

static portMUX_TYPE ble_mux = portMUX_INITIALIZER_UNLOCKED;

static int ble_gap_event(struct ble_gap_event *event, void *arg);



// Reads the MCP9808 temperature in C.
float Temp_read(void)
{
    uint8_t Buffer[2];
    if (read_reg(Temp_dev, 0x05, Buffer, 2) != ESP_OK) return -999.0f;

    uint8_t upper = Buffer[0] & 0x1F;   // clear flag bits
    float temp;
    if (upper & 0x10) {            // sign bit set -> negative
        upper &= 0x0F;
        temp = 256.0f - (upper * 16.0f + Buffer[1] / 16.0f);
    } else {
        temp = upper * 16.0f + Buffer[1] / 16.0f;
    }
    return temp;
}

// Reads one red and IR sample from the MAX30102 FIFO.
bool Heart_read_sample(uint32_t *red, uint32_t *ir)
{
    uint8_t wr, rd;
    read_reg(Heart_dev, 0x04, &wr, 1);
    read_reg(Heart_dev, 0x06, &rd, 1);
    if (((wr - rd) & 0x1F) == 0) return false;   // FIFO empty

    uint8_t b[6];
    if (read_reg(Heart_dev, 0x07, b, 6) != ESP_OK) return false;

    *red = (((uint32_t)b[0] << 16) | (b[1] << 8) | b[2]) & 0x3FFFF;
    *ir  = (((uint32_t)b[3] << 16) | (b[4] << 8) | b[5]) & 0x3FFFF;
    return true;
}

// Exponential moving average for the temperature.
float PreviousEma = 0;

float EMAFilter(float sample){
    float Ema;
    if(!PreviousEma){
        PreviousEma = sample;
    return sample;
    }
    else{
    Ema =(ALPHA * sample) + (1 - ALPHA) * PreviousEma;
    PreviousEma = Ema;
    return Ema;
    }
}

// Sends a page-format bitmap to the OLED.
void OLED_WriteBuffer(i2c_master_dev_handle_t dev, const uint8_t *bitmap)
{
    uint8_t line[OLED_W + 1];
    line[0] = 0x40;                          // 0x40 = data stream

    for (int page = 0; page < 7; page++) {
        write_reg(Oled_dev, 0x00, 0xB0 | page);          // set page
        write_reg(Oled_dev, 0x00, 0x00);                 // column low nibble = 0
        write_reg(Oled_dev, 0x00, 0x10);                 // column high nibble = 0

        memcpy(&line[1], &bitmap[page * OLED_W], OLED_W);
        ESP_ERROR_CHECK(i2c_master_transmit(dev, line, sizeof(line), -1));
    }
}

// Converts a row-by-row bitmap to the OLED page format.
void horizontal_to_pages(uint8_t *src, uint8_t *dst)
{
    const int stride = OLED_W / 8;         // bytes per row in source
    memset(dst, 0, OLED_W * OLED_H / 8);

    for (int y = 0; y < OLED_H; y++) {
        for (int x = 0; x < OLED_W; x++) {
            uint8_t byte = src[y * stride + (x / 8)];
            if (byte & (0x80 >> (x % 8))) {              // MSB = leftmost pixel
                dst[(y / 8) * OLED_W + x] |= (1 << (y % 8));  // LSB = top of page
            }
        }
    }
}

// Draws one digit, blank or dash at a screen position.
void PrintNum(int pos, uint8_t digit, uint8_t *Bitmap) {
    int Start = 0;
    uint8_t TempBuf[1024];
    uint8_t font5x8[12][8] = {
    {0x38,0x44,0x44,0x4C,0x54,0x64,0x44,0x38}, //0
    {0x10,0x30,0x50,0x10,0x10,0x10,0x10,0x7C}, // 1
    {0x78,0x0C,0x0C,0x0C,0x38,0x60,0x60,0x7C}, //2
    {0x7C,0x0C,0x0C,0x7C,0x7C,0x0C,0x0C,0x7C}, // 3
    {0x4C,0x4C,0x4C,0x7C,0x0C,0x0C,0x0C,0x0C},// 4
    {0x7C,0x60,0x60,0x7C,0x7C,0x0C,0x0C,0x7C}, //5
    {0x7C,0x40,0x40,0x40,0x7C,0x44,0x44,0x7C}, //6
    {0x7C,0x7C,0x0C,0x0C,0x0C,0x0C,0x0C,0x0C}, //7
    {0x38,0x44,0x44,0x44,0x7C,0x44,0x44,0x38}, // 8
    {0x38,0x44,0x44,0x44,0x7C,0x04,0x44,0x78}, // 9
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},//Clear
    {0x00,0x00,0x00,0x7C,0x7C,0x00,0x00,0x00} // - (dash)
    };
    switch (pos)
    {
    case 1:
        Start = 154;
        break;
    case 2:
        Start = 155;
        break;
    case 3:
        Start = 156;
        break;
    case 4:
        Start = 362;
        break;
    case 5:
        Start = 363;
        break;
    case 6:
        Start = 364;
        break;   
    case 7:
        Start = 682;
        break;
    case 8:
        Start = 683;
        break;
    case 9:
        Start = 685;
        break;   
    }
    for(int i = 0; i < 8; i++){

        Bitmap[Start + (i * 16)] = font5x8[digit][i];
    }
    horizontal_to_pages(Bitmap,TempBuf);
    OLED_WriteBuffer(Oled_dev,TempBuf);

}

// Draws a reading and blanks unused positions.
void PrintReading(int Start, const uint8_t *Reading, uint8_t len, uint8_t *Bitmap){
    for(int i = 0; i < 3; i++){
        uint8_t digit = (i < len) ? Reading[i] : 10;   // 10 = blank, so no old digit is left behind
        PrintNum(Start + i, digit, Bitmap);
    }
}

// Finds which vital signs are out of range in the window.
uint8_t AlertReasons(const float *window, int rows)
{
    float bpm_avg = 0, spo2_avg = 0, temp_avg = 0;
    for (int i = 0; i < rows; i++) {
        bpm_avg  += window[i * 3 + 0];
        spo2_avg += window[i * 3 + 1];
        temp_avg += window[i * 3 + 2];
    }
    bpm_avg  /= rows;
    spo2_avg /= rows;
    temp_avg /= rows;

    float bpm_var = 0;
    for (int i = 0; i < rows; i++) {
        float d = window[i * 3 + 0] - bpm_avg;
        bpm_var += d * d;
    }
    float bpm_std = sqrtf(bpm_var / rows);

    uint8_t reasons = 0;
    if (bpm_avg > HR_HIGH)     reasons |= REASON_HIGH_HR;
    if (bpm_avg < HR_LOW)      reasons |= REASON_LOW_HR;
    if (bpm_std > HR_STD_MAX)  reasons |= REASON_IRREG_HR;
    if (spo2_avg < SPO2_LOW)   reasons |= REASON_LOW_SPO2;
    if (temp_avg > TEMP_HIGH)  reasons |= REASON_HIGH_TEMP;
    if (temp_avg < TEMP_LOW)   reasons |= REASON_LOW_TEMP;
    return reasons;
}

// Standard deviation of BPM (col 0) or SpO2 (col 1) over the window.
float WindowStd(const float *window, int rows, int col)
{
    float mean = 0;
    for (int i = 0; i < rows; i++) mean += window[i * 3 + col];
    mean /= rows;

    float var = 0;
    for (int i = 0; i < rows; i++) {
        float d = window[i * 3 + col] - mean;
        var += d * d;
    }
    return sqrtf(var / rows);
}

// Prints the alert and one line per reason.
void PrintAlertReasons(uint8_t reasons)
{
    printf("<<< ALERT >>>\n");
    if (reasons & REASON_HIGH_HR)   printf("  High heart rate (possible tachycardia)\n");
    if (reasons & REASON_LOW_HR)    printf("  Low heart rate (possible bradycardia)\n");
    if (reasons & REASON_IRREG_HR)  printf("  Irregular heart rate\n");
    if (reasons & REASON_LOW_SPO2)  printf("  Low oxygen (possible hypoxia)\n");
    if (reasons & REASON_HIGH_TEMP) printf("  High skin temperature\n");
    if (reasons & REASON_LOW_TEMP)  printf("  Low skin temperature\n");
    if (reasons == 0)               printf("  Unusual reading, check sensor\n");
}

// Shows the ALERT screen for 2 s, then redraws the normal screen.
void OledShowAlert(uint8_t *AlertScreen, uint8_t *BaseScreen){
    static uint8_t TempBuf[1024];
    horizontal_to_pages(AlertScreen,TempBuf);
    OLED_WriteBuffer(Oled_dev,TempBuf);
    vTaskDelay(pdMS_TO_TICKS(2000));
    horizontal_to_pages(BaseScreen,TempBuf);
    OLED_WriteBuffer(Oled_dev,TempBuf);
}

// Shows dashes while the first reading is being measured.
void OledShowMeasuring(uint8_t *Bitmap){
    const uint8_t Dash[3] = {11,11,11};
    PrintReading(1,Dash,3,Bitmap);
    PrintReading(4,Dash,3,Bitmap);
    PrintReading(7,Dash,3,Bitmap);
}

// Draws BPM, SpO2 and temperature.
void OledShowReadings(const display_msg_t *m, uint8_t *Bitmap){
    PrintReading(1,m->bpm_digits,m->bpm_len,Bitmap);
    PrintReading(4,m->spo2_digits,m->spo2_len,Bitmap);
    PrintReading(7,m->temp_digits,3,Bitmap);
}

// Blanks all readings (no finger).
void OledClearReadings(uint8_t *Bitmap){
    const uint8_t Clear[3] = {10,10,10};
    PrintReading(1,Clear,3,Bitmap);
    PrintReading(4,Clear,3,Bitmap);
    PrintReading(7,Clear,3,Bitmap);
}

// Clears the whole screen.
void OLED_Clear()
{
    int length = 1023;
    uint8_t buffer[length];

    buffer[0] = 0x40; // Data control byte

    for (int i = 0; i < length; i++)
        buffer[i + 1] = 0;

    i2c_master_transmit(Oled_dev, buffer,
                        length + 1, -1);
}

// Splits 0-999 into digits.
int split_digits(int v, uint8_t *out)
{
    if (v < 0)   v = 0;
    if (v > 999) v = 999;
    if (v >= 100) { out[0] = v / 100; out[1] = (v / 10) % 10; out[2] = v % 10; return 3; }
    if (v >= 10)  { out[0] = v / 10;  out[1] = v % 10;                         return 2; }
    out[0] = v;
    return 1;
}


// Sends to the display queue, dropping the oldest message if full.
void display_send(QueueHandle_t display,const display_msg_t *m)
{
    if (xQueueSend(display, m, 0) != pdTRUE) {
        display_msg_t discard;
        xQueueReceive(display, &discard, 0);
        xQueueSend(display, m, 0);
    }
}

// Answers a read request from the PC with the latest packet.
static int sensor_chr_access(uint16_t conn_handle,
                             uint16_t attr_handle,
                             struct ble_gatt_access_ctxt *ctxt,
                             void *arg)
{
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        uint8_t  buffer[BLE_PAYLOAD_MAX];
        uint16_t len;

        portENTER_CRITICAL(&ble_mux);
        len = latest_payload_len;
        memcpy(buffer, latest_payload, len);
        portEXIT_CRITICAL(&ble_mux);

        return os_mbuf_append(ctxt->om, buffer, len) == 0
               ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

// GATT table: one service with one characteristic (READ + NOTIFY).
static const struct ble_gatt_svc_def gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID128_DECLARE(SERVICE_UUID),
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid       = BLE_UUID128_DECLARE(CHAR_UUID),
                .access_cb  = sensor_chr_access,
                .flags      = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &sensor_chr_handle,
            },
            { 0 }
        },
    },
    { 0 }
};

// Advertises as "HeartBeatMonitor" so the PC can find and connect.
static void ble_app_advertise(void)
{
    struct ble_hs_adv_fields  fields;
    struct ble_gap_adv_params adv_params;
    int rc;

    memset(&fields, 0, sizeof(fields));
    fields.flags            = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name             = (uint8_t *)BLE_DEVICE_NAME;
    fields.name_len         = strlen(BLE_DEVICE_NAME);
    fields.name_is_complete = 1;

    rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "Advertising fields error: rc=%d", rc);
        return;
    }

    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;

    rc = ble_gap_adv_start(ble_addr_type, NULL, BLE_HS_FOREVER,
                           &adv_params, ble_gap_event, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "Advertising start error: rc=%d", rc);
    } else {
        ESP_LOGI(TAG, "BLE advertising started");
    }
}

// Handles connect, subscribe, disconnect and MTU events.
// Advertising restarts after a disconnect.
static int ble_gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {

    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            portENTER_CRITICAL(&ble_mux);
            client_conn_handle    = event->connect.conn_handle;
            notifications_enabled = false;
            portEXIT_CRITICAL(&ble_mux);
            ESP_LOGI(TAG, "Client connected");
        } else {
            ESP_LOGE(TAG, "Connection failed: status=%d", event->connect.status);
            ble_app_advertise();
        }
        break;

    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == sensor_chr_handle) {
            portENTER_CRITICAL(&ble_mux);
            notifications_enabled = event->subscribe.cur_notify;
            portEXIT_CRITICAL(&ble_mux);
            ESP_LOGI(TAG, "Notifications: %s",
                     event->subscribe.cur_notify ? "ENABLED" : "DISABLED");
        }
        break;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "Client disconnected, reason=%d", event->disconnect.reason);
        portENTER_CRITICAL(&ble_mux);
        client_conn_handle    = BLE_HS_CONN_HANDLE_NONE;
        notifications_enabled = false;
        portEXIT_CRITICAL(&ble_mux);
        ble_app_advertise();
        break;
    
    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "MTU = %d", event->mtu.value);
        break;
    
    default:
        break;
    }
    return 0;
}

// Runs when the BLE host is ready: sets the address and starts advertising.
static void ble_app_on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    assert(rc == 0);
    rc = ble_hs_id_infer_auto(0, &ble_addr_type);
    assert(rc == 0);
    ESP_LOGI(TAG, "BLE host synchronized");
    ble_app_advertise();
}

// Logs the reason if the BLE host resets.
static void ble_on_reset(int reason)
{
    ESP_LOGE(TAG, "BLE host reset, reason=%d", reason);
}

// FreeRTOS task that runs the NimBLE host.
static void ble_host_task(void *param)
{
    ESP_LOGI(TAG, "BLE host task started");
    nimble_port_run();
    nimble_port_freertos_deinit();
}

// Starts NimBLE and registers the GATT service.
void ble_start(void)
{
    int rc;

    ESP_ERROR_CHECK(nimble_port_init());

    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set(BLE_DEVICE_NAME);

    rc = ble_gatts_count_cfg(gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "GATT count failed: rc=%d", rc);
        return;
    }
    rc = ble_gatts_add_svcs(gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "GATT register failed: rc=%d", rc);
        return;
    }

    ble_hs_cfg.sync_cb  = ble_app_on_sync;
    ble_hs_cfg.reset_cb = ble_on_reset;

    nimble_port_freertos_init(ble_host_task);
}

// Stores the latest packet and notifies the PC if subscribed.
int ble_send_value(const void *data, uint16_t len)
{
    if (data == NULL || len == 0 || len > BLE_PAYLOAD_MAX) {
        return -1;
    }

    portENTER_CRITICAL(&ble_mux);
    memcpy(latest_payload, data, len);
    latest_payload_len = len;
    uint16_t conn       = client_conn_handle;
    bool     subscribed = notifications_enabled;
    portEXIT_CRITICAL(&ble_mux);

    if (conn == BLE_HS_CONN_HANDLE_NONE || !subscribed) {
        return -2;
    }

    struct os_mbuf *om = ble_hs_mbuf_from_flat(data, len);
    if (om == NULL) {
        return -3;
    }

    int rc = ble_gatts_notify_custom(conn, sensor_chr_handle, om);
    if (rc != 0) {
        ESP_LOGW(TAG, "Notify failed: rc=%d", rc);
        return -4;
    }
    return 0;
}
