/******************************************************************************
 * File:        Drivers.h
 * Author:      Mauricio & Gianluca & Andrei
 * Description:
 * Central header file for the wearable health monitoring system. Defines
 * hardware configuration macros, sensor parameters, sampling settings,
 * filtering constants, and anomaly detection thresholds.
 *
 * Also contains the BLE service and characteristic UUIDs, sensor data
 * structures, OLED display message structures, and function prototypes
 * required by the different system modules.
 *
 * Acts as the shared interface between the hardware drivers, sensor
 * processing, OLED display, anomaly detection, and BLE communication
 * components.
 *
 ******************************************************************************/
#ifndef Drivers_H
#define Drivers_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include <driver/i2c_master.h>
#include <driver/gpio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
//MACROS FOR I2C COMMUNICATION Bus 1
#define I2C_SDAONE       GPIO_NUM_21
#define I2C_SCLONE       GPIO_NUM_22
#define TEMP_ADDR  0x18
#define HEART_ADDR 0x57
//MACROS FOR I2C COMMUNICATION BUS 2
#define I2C_SDATWO       GPIO_NUM_26
#define I2C_SCLTWO       GPIO_NUM_25
#define OLED_ADDR 0x3C
#define OLED_FREQ 400000
#define OLED_W 128
#define OLED_H 64
#define I2C_TIMEOUT   100   // ms

//Filters
#define ALPHA 0.5

//Sampling and anomaly detection
#define SAMPLE_PERIOD_MS    100     // one sample every 100 ms (10 Hz)
#define ANOMALY_THRESHOLD   1.2f    // score above this = abnormal
#define ALERT_NEEDED        3       // alert if 3 of the last 5 windows were abnormal
#define ALERT_WINDOW        5
#define ANOMALY_MAX_ROWS    60      // size of the window buffer (the model uses 10 rows)
#define FINGER_IR_MIN        50000
#define FINGER_RED_MIN       30000
#define FINGER_LOST_SAMPLES  5      // 5 x 100 ms = 0.5 s below threshold => finger is gone

//Alert reasons: checked on the 10 s window after the model raises an alert
#define HR_HIGH          100.0f    // BPM
#define HR_LOW           60.0f     // BPM
#define HR_STD_MAX       15.0f     // BPM std dev over the window
#define SPO2_LOW         92.0f     // %
#define TEMP_HIGH        35.0f     // finger skin temperature, C
#define TEMP_LOW         24.0f
#define REASON_HIGH_HR   0x01
#define REASON_LOW_HR    0x02
#define REASON_IRREG_HR  0x04
#define REASON_LOW_SPO2  0x08
#define REASON_HIGH_TEMP 0x10
#define REASON_LOW_TEMP  0x20

//BLE UUIDS
// Service: 4fafc201-1fb5-459e-8fcc-c5c9c331914b
#define SERVICE_UUID \
    0x4B, 0x91, 0x31, 0xC3, 0xC9, 0xC5, 0xCC, 0x8F, \
    0x9E, 0x45, 0xB5, 0x1F, 0x01, 0xC2, 0xAF, 0x4F

// Characteristic: beb5483e-36e1-4688-b7f5-ea07361b26a8
#define CHAR_UUID \
    0xA8, 0x26, 0x1B, 0x36, 0x07, 0xEA, 0xF5, 0xB7, \
    0x88, 0x46, 0xE1, 0x36, 0x3E, 0x48, 0xB5, 0xBE

#define BLE_PAYLOAD_MAX 24
#define BLE_DEVICE_NAME "HeartBeatMonitor"

typedef struct {
    float bpm_avg;      // beats/min
    float spo2_avg;     // %
    float temp_avg;     // °C
    float bpm_std;      // beats/min
    float spo2_std;     // %
    uint8_t reasons;    // bitmask of alert reasons (see REASON_* macros)
} sensor_data_t;

static_assert(sizeof(sensor_data_t) == 24, "BLE packet must be 24 bytes");

//Handle Variables for I2C
i2c_master_bus_handle_t busSensor;
i2c_master_bus_handle_t busOled;
i2c_master_dev_handle_t Temp_dev;
i2c_master_dev_handle_t Heart_dev;
i2c_master_dev_handle_t Oled_dev;

//Queue Structure
typedef struct {
    bool    finger;            // false => show "no finger"
    bool    alert;
    bool    measuring;         // finger is on but the first reading isn't ready yet
    uint8_t bpm_digits[3];  uint8_t bpm_len;    // e.g. 113.4 -> {1,1,3} len 3 | 72.5 -> {7,2} len 2
    uint8_t spo2_digits[3]; uint8_t spo2_len;   // e.g. 98.4 -> {9,8} len 2 | 100 -> {1,0,0} len 3
    uint8_t temp_digits[3];                     // e.g. 36.52 -> {3,6,5} (draw the dot after digit 2)
} display_msg_t;
//Prototypes for I2C functions

void i2c_init(void);
esp_err_t read_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *buf, size_t len);
esp_err_t write_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val);

void Heart_init(void);
void Oled_init(void);

//Reading or Actions related to I2C
float Temp_read(void);
bool Heart_read_sample(uint32_t *red, uint32_t *ir);
//Filters
float EMAFilter(float sample);
//Oled
void OLED_WriteBuffer(i2c_master_dev_handle_t dev, const uint8_t *bitmap);
void horizontal_to_pages(uint8_t *src, uint8_t *dst);
void PrintNum(int pos, uint8_t digit, uint8_t *Bitmap);
void PrintReading(int Start, const uint8_t *Reading, uint8_t len, uint8_t *Bitmap);
int split_digits(int v, uint8_t *out);
void OledShowReadings( const display_msg_t *m,uint8_t *Bitmap);
void OledClearReadings(uint8_t *Bitmap);
void OledShowMeasuring(uint8_t *Bitmap);
void OledShowAlert(uint8_t *AlertScreen, uint8_t *BaseScreen);
//Alert reasons
uint8_t AlertReasons(const float *window, int rows);
void PrintAlertReasons(uint8_t reasons);
//Queue
void display_send(QueueHandle_t display,const display_msg_t *m);
//BLE Functions
void ble_start(void);
int ble_send_value(const void *data, uint16_t len);
//Std functions
float WindowStd(const float *window, int rows, int col);
#endif
