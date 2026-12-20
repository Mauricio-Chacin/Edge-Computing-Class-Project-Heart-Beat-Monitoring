/******************************************************************************
 * File:        Drivers.h
 * Author:      Mauricio Chacin
 *		        Gianluca D'Altorio
 *		        Andrei Prodan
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
// I2C bus 1: temperature and heart rate sensors
#define I2C_SDAONE       GPIO_NUM_21
#define I2C_SCLONE       GPIO_NUM_22
#define TEMP_ADDR  0x18
#define HEART_ADDR 0x57
// I2C bus 2: OLED display
#define I2C_SDATWO       GPIO_NUM_26
#define I2C_SCLTWO       GPIO_NUM_25
#define OLED_ADDR 0x3C
#define OLED_FREQ 400000
#define OLED_W 128
#define OLED_H 64
#define I2C_TIMEOUT   100   // ms

// Filters
#define ALPHA 0.5

// Sampling and anomaly detection
#define SAMPLE_PERIOD_MS    100     // one sample every 100 ms (10 Hz)
#define ANOMALY_THRESHOLD   1.2f    // score above this = abnormal
#define ALERT_NEEDED        3       // alert if 3 of the last 5 windows were abnormal
#define ALERT_WINDOW        5
#define ANOMALY_MAX_ROWS    60      // size of the window buffer (the model uses 10 rows)
#define FINGER_IR_MIN        50000
#define FINGER_RED_MIN       30000
#define FINGER_LOST_SAMPLES  5      // 5 x 100 ms = 0.5 s below threshold => finger is gone

// Alert reasons: checked on the 10 s window after the model raises an alert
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

// BLE UUIDs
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

// I2C bus and device handles
i2c_master_bus_handle_t busSensor;
i2c_master_bus_handle_t busOled;
i2c_master_dev_handle_t Temp_dev;
i2c_master_dev_handle_t Heart_dev;
i2c_master_dev_handle_t Oled_dev;

// Message sent from the sensor task to the display task
typedef struct {
    bool    finger;            // false => show "no finger"
    bool    alert;
    bool    measuring;         // finger is on but the first reading isn't ready yet
    uint8_t bpm_digits[3];  uint8_t bpm_len;    // e.g. 113.4 -> {1,1,3} len 3 | 72.5 -> {7,2} len 2
    uint8_t spo2_digits[3]; uint8_t spo2_len;   // e.g. 98.4 -> {9,8} len 2 | 100 -> {1,0,0} len 3
    uint8_t temp_digits[3];                     // e.g. 36.52 -> {3,6,5} (draw the dot after digit 2)
} display_msg_t;
/* Function prototypes. Each function is described here; the code is in
 * Helpers.c (hardware setup) and Functions.c (everything else). */

/* ---------- Hardware setup (Helpers.c) ---------- */

/******************************************************************************
 * Function:    i2c_init
 * Description: Creates the two I2C buses (bus 1 for the sensors on GPIO21/22,
 *              bus 2 for the OLED on GPIO26/25 at 400 kHz) and adds the
 *              MCP9808, MAX30102 and OLED devices.
 * Parameters:  None.
 * Returns:     void.
 ******************************************************************************/
void i2c_init(void);

/******************************************************************************
 * Function:    read_reg
 * Description: Reads one or more bytes starting at a device register.
 * Parameters:  dev - I2C device. reg - register address. buf - where the
 *              bytes are stored. len - number of bytes to read.
 * Returns:     ESP_OK on success, otherwise an ESP-IDF error code.
 ******************************************************************************/
esp_err_t read_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *buf, size_t len);

/******************************************************************************
 * Function:    write_reg
 * Description: Writes one byte to a device register.
 * Parameters:  dev - I2C device. reg - register address. val - value to
 *              write.
 * Returns:     ESP_OK on success, otherwise an ESP-IDF error code.
 ******************************************************************************/
esp_err_t write_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val);

/******************************************************************************
 * Function:    Heart_init
 * Description: Resets and configures the MAX30102: SpO2 mode (red + IR), 400
 *              samples/s averaged 4 at a time (100 samples/s), 411 us LED
 *              pulse, 4096 nA range and about 7 mA per LED. Prints the part
 *              ID to check the sensor is connected.
 * Parameters:  None.
 * Returns:     void.
 ******************************************************************************/
void Heart_init(void);

/******************************************************************************
 * Function:    Oled_init
 * Description: Sends the SSD1306 start-up commands (clock, 64-row multiplex,
 *              charge pump, horizontal addressing, contrast) and turns the
 *              display on.
 * Parameters:  None.
 * Returns:     void.
 ******************************************************************************/
void Oled_init(void);

/* ---------- Sensors and filtering (Functions.c) ---------- */

/******************************************************************************
 * Function:    Temp_read
 * Description: Reads the MCP9808 temperature register and converts it to
 *              degrees Celsius.
 * Parameters:  None.
 * Returns:     The temperature (float) in C, or -999 if the read failed.
 ******************************************************************************/
float Temp_read(void);

/******************************************************************************
 * Function:    Heart_read_sample
 * Description: Reads one red and IR sample from the MAX30102 FIFO, if a new
 *              one is available.
 * Parameters:  red, ir - where the 18-bit samples are stored.
 * Returns:     true if a sample was read, false if the FIFO was empty or the
 *              read failed.
 ******************************************************************************/
bool Heart_read_sample(uint32_t *red, uint32_t *ir);

/******************************************************************************
 * Function:    EMAFilter
 * Description: Smooths the temperature with an exponential moving average
 *              (weight ALPHA = 0.5). The first sample is returned unchanged.
 * Parameters:  sample - newest temperature reading.
 * Returns:     The smoothed value (float).
 ******************************************************************************/
float EMAFilter(float sample);

/* ---------- OLED display (Functions.c) ---------- */

/******************************************************************************
 * Function:    OLED_WriteBuffer
 * Description: Sends a bitmap in the OLED's page format to the screen, one
 *              8-pixel-tall page at a time.
 * Parameters:  dev - OLED device. bitmap - 1024-byte screen in page format.
 * Returns:     void.
 ******************************************************************************/
void OLED_WriteBuffer(i2c_master_dev_handle_t dev, const uint8_t *bitmap);

/******************************************************************************
 * Function:    horizontal_to_pages
 * Description: Converts a row-by-row bitmap (1 bit per pixel, leftmost pixel
 *              in the top bit) into the OLED's page format (each byte is 8
 *              pixels stacked vertically).
 * Parameters:  src - row-by-row bitmap. dst - output in page format.
 * Returns:     void.
 ******************************************************************************/
void horizontal_to_pages(uint8_t *src, uint8_t *dst);

/******************************************************************************
 * Function:    PrintNum
 * Description: Draws one character at one of the 9 digit positions (1-3 BPM,
 *              4-6 SpO2, 7-9 temperature) and refreshes the screen. digit 0-9
 *              is a number, 10 is a blank and 11 is a dash.
 * Parameters:  pos - digit position (1-9). digit - character to draw. Bitmap
 *              - screen bitmap to draw into.
 * Returns:     void.
 ******************************************************************************/
void PrintNum(int pos, uint8_t digit, uint8_t *Bitmap);

/******************************************************************************
 * Function:    PrintReading
 * Description: Draws a reading's digits from position Start and blanks the
 *              unused positions, so no old digit is left behind.
 * Parameters:  Start - first position. Reading - digits. len - number of
 *              digits. Bitmap - screen bitmap.
 * Returns:     void.
 ******************************************************************************/
void PrintReading(int Start, const uint8_t *Reading, uint8_t len, uint8_t *Bitmap);

/******************************************************************************
 * Function:    split_digits
 * Description: Splits a whole number (clamped to 0-999) into its digits.
 * Parameters:  v - number to split. out - where the digits are stored.
 * Returns:     The number of digits (int), 1 to 3.
 ******************************************************************************/
int split_digits(int v, uint8_t *out);

/******************************************************************************
 * Function:    OledShowReadings
 * Description: Draws the BPM, SpO2 and temperature from a display message.
 * Parameters:  m - display message. Bitmap - screen bitmap.
 * Returns:     void.
 ******************************************************************************/
void OledShowReadings( const display_msg_t *m,uint8_t *Bitmap);

/******************************************************************************
 * Function:    OledClearReadings
 * Description: Blanks all the reading positions (used when no finger is on
 *              the sensor).
 * Parameters:  Bitmap - screen bitmap.
 * Returns:     void.
 ******************************************************************************/
void OledClearReadings(uint8_t *Bitmap);

/******************************************************************************
 * Function:    OledShowMeasuring
 * Description: Shows dashes in every reading position while the first reading
 *              is being measured.
 * Parameters:  Bitmap - screen bitmap.
 * Returns:     void.
 ******************************************************************************/
void OledShowMeasuring(uint8_t *Bitmap);

/******************************************************************************
 * Function:    OledShowAlert
 * Description: Shows the ALERT screen for 2 seconds, then redraws the normal
 *              screen.
 * Parameters:  AlertScreen - ALERT bitmap. BaseScreen - normal screen bitmap.
 * Returns:     void.
 ******************************************************************************/
void OledShowAlert(uint8_t *AlertScreen, uint8_t *BaseScreen);

/******************************************************************************
 * Function:    OLED_Clear
 * Description: Clears the whole screen by sending a buffer of zeros. Called
 *              once at start-up.
 * Parameters:  None.
 * Returns:     void.
 ******************************************************************************/
void OLED_Clear(void);

/* ---------- Alerts and statistics (Functions.c) ---------- */

/******************************************************************************
 * Function:    AlertReasons
 * Description: Works out the likely cause of an alert. Averages BPM, SpO2 and
 *              temperature over the window, computes the BPM standard
 *              deviation and sets a REASON_* bit for each value outside its
 *              threshold. Only called after the model raises an alert.
 * Parameters:  window - rows of bpm, spo2, temp. rows - number of rows.
 * Returns:     A bitmask (uint8_t) of REASON_* bits, 0 if nothing is out of
 *              range.
 ******************************************************************************/
uint8_t AlertReasons(const float *window, int rows);

/******************************************************************************
 * Function:    PrintAlertReasons
 * Description: Prints <<< ALERT >>> and one line per reason to the serial
 *              monitor, or "Unusual reading, check sensor" if no reason
 *              applies.
 * Parameters:  reasons - bitmask from AlertReasons().
 * Returns:     void.
 ******************************************************************************/
void PrintAlertReasons(uint8_t reasons);

/******************************************************************************
 * Function:    WindowStd
 * Description: Computes the standard deviation of one column over the window.
 *              Used for the BPM and SpO2 variation sent over BLE.
 * Parameters:  window - rows of bpm, spo2, temp. rows - number of rows. col -
 *              0 for BPM, 1 for SpO2.
 * Returns:     The standard deviation (float).
 ******************************************************************************/
float WindowStd(const float *window, int rows, int col);

/* ---------- Queues (Functions.c) ---------- */

/******************************************************************************
 * Function:    display_send
 * Description: Sends a message to the display queue. If the queue is full,
 *              the oldest message is dropped so the newest always gets
 *              through.
 * Parameters:  display - display queue. m - message to send.
 * Returns:     void.
 ******************************************************************************/
void display_send(QueueHandle_t display,const display_msg_t *m);

/* ---------- BLE (Functions.c) ---------- */

/******************************************************************************
 * Function:    ble_start
 * Description: Starts the NimBLE stack, registers the GAP and GATT services
 *              and the sensor characteristic, and starts the BLE host task.
 *              Advertising starts once the host is ready.
 * Parameters:  None.
 * Returns:     void.
 ******************************************************************************/
void ble_start(void);

/******************************************************************************
 * Function:    ble_send_value
 * Description: Stores the latest packet (so a read request gets it) and sends
 *              it as a notification if the PC is connected and subscribed.
 * Parameters:  data - packet to send. len - size in bytes (at most 24).
 * Returns:     0 if sent, -1 invalid data, -2 no subscribed client, -3 out of
 *              memory, -4 notification failed.
 ******************************************************************************/
int ble_send_value(const void *data, uint16_t len);

#endif
