#include "touch/cap_touch.h"

#include "sdkconfig.h"

#if CONFIG_WAZE_HUD_BOARD_WS_S3_TOUCH_28 && CONFIG_WAZE_HUD_WS_TOUCH_ENABLE

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace waze_hud {
namespace {

constexpr char kTag[] = "CAPTOUCH";

// Touch pins of the Waveshare board (dedicated I2C bus, not the IMU/RTC one).
constexpr gpio_num_t kSda = GPIO_NUM_1;
constexpr gpio_num_t kRst = GPIO_NUM_2;
constexpr gpio_num_t kScl = GPIO_NUM_3;
constexpr gpio_num_t kInt = GPIO_NUM_4;

constexpr uint8_t kAddrCst328 = 0x1A;   // V1
constexpr uint8_t kAddrCst3530 = 0x58;  // V2
constexpr uint32_t kI2cSpeedHz = 400000;
constexpr int kXferTimeoutMs = 20;
constexpr int64_t kProbeIntervalUs = 1000 * 1000;
constexpr uint8_t kReadFailuresBeforeRedetect = 100;
constexpr uint8_t kMaxPoints = 5;

enum class Chip : uint8_t { Unknown, Cst328, Cst3530 };

i2c_master_bus_handle_t gBus = nullptr;
i2c_master_dev_handle_t gDev328 = nullptr;
i2c_master_dev_handle_t gDev3530 = nullptr;
Chip gChip = Chip::Unknown;
bool gReady = false;
uint8_t gFailures = 0;
int64_t gNextProbeUs = 0;

#if CONFIG_WAZE_HUD_WS_TOUCH_CST328
constexpr bool kForced = true;
constexpr Chip kForcedChip = Chip::Cst328;
#elif CONFIG_WAZE_HUD_WS_TOUCH_CST3530
constexpr bool kForced = true;
constexpr Chip kForcedChip = Chip::Cst3530;
#else
constexpr bool kForced = false;
constexpr Chip kForcedChip = Chip::Unknown;
#endif

esp_err_t writeBytes(i2c_master_dev_handle_t dev, const uint8_t *data, size_t length) {
    return i2c_master_transmit(dev, data, length, kXferTimeoutMs);
}

esp_err_t readRegister(i2c_master_dev_handle_t dev, const uint8_t *reg, size_t regLength,
                       uint8_t *out, size_t outLength) {
    return i2c_master_transmit_receive(dev, reg, regLength, out, outLength, kXferTimeoutMs);
}

// ---- CST328 (V1): 7-bit 0x1A, 16-bit big-endian register addresses ----------
// Report block at 0xD000: finger count = low nibble of byte 5. After every
// read the host writes 0 to 0xD005 and the sync byte 0xAB to 0xD000.
esp_err_t startCst328() {
    const uint8_t normalMode[] = {0xD1, 0x09};
    ESP_RETURN_ON_ERROR(writeBytes(gDev328, normalMode, sizeof(normalMode)), kTag,
                        "CST328 normal-mode write failed");
    const uint8_t reg[] = {0xD0, 0x00};
    uint8_t dummy = 0;
    (void)readRegister(gDev328, reg, sizeof(reg), &dummy, 1);
    const uint8_t sync[] = {0xD0, 0x00, 0xAB};
    return writeBytes(gDev328, sync, sizeof(sync));
}

esp_err_t pollCst328(bool &touched) {
    const uint8_t reg[] = {0xD0, 0x00};
    uint8_t data[7] = {};
    ESP_RETURN_ON_ERROR(readRegister(gDev328, reg, sizeof(reg), data, sizeof(data)), kTag,
                        "CST328 read failed");
    const uint8_t count = data[5] & 0x0F;
    touched = count >= 1 && count <= kMaxPoints;
    const uint8_t clearCount[] = {0xD0, 0x05, 0x00};
    const uint8_t sync[] = {0xD0, 0x00, 0xAB};
    (void)writeBytes(gDev328, clearCount, sizeof(clearCount));
    (void)writeBytes(gDev328, sync, sizeof(sync));
    return ESP_OK;
}

// ---- CST3530 (V2): 7-bit 0x58, 32-bit big-endian register addresses ---------
// Report block at 0xD0070000, 9 bytes: finger count = low nibble of byte 3.
// Every frame is acknowledged by writing the bare address 0xD00002AB.
esp_err_t pollCst3530(bool &touched) {
    const uint8_t reg[] = {0xD0, 0x07, 0x00, 0x00};
    uint8_t data[9] = {};
    ESP_RETURN_ON_ERROR(readRegister(gDev3530, reg, sizeof(reg), data, sizeof(data)), kTag,
                        "CST3530 read failed");
    const uint8_t count = data[3] & 0x0F;
    touched = count >= 1 && count <= kMaxPoints;
    const uint8_t ack[] = {0xD0, 0x00, 0x02, 0xAB};
    (void)writeBytes(gDev3530, ack, sizeof(ack));
    return ESP_OK;
}

void detectChip() {
    if (kForced) {
        gChip = kForcedChip;
        if (gChip == Chip::Cst328) (void)startCst328();
        ESP_LOGI(kTag, "Touch controller forced to %s",
                 gChip == Chip::Cst328 ? "CST328 (V1)" : "CST3530 (V2)");
        return;
    }
    if (i2c_master_probe(gBus, kAddrCst328, kXferTimeoutMs) == ESP_OK) {
        if (startCst328() == ESP_OK) {
            gChip = Chip::Cst328;
            ESP_LOGI(kTag, "Touch controller detected: CST328 (V1) at 0x%02X", kAddrCst328);
            return;
        }
    }
    // CST3530 can sleep until the first touch; a missed probe is retried later.
    if (i2c_master_probe(gBus, kAddrCst3530, kXferTimeoutMs) == ESP_OK) {
        gChip = Chip::Cst3530;
        ESP_LOGI(kTag, "Touch controller detected: CST3530 (V2) at 0x%02X", kAddrCst3530);
    }
}

}  // namespace

esp_err_t capTouchInit() {
    gpio_config_t intCfg{};
    intCfg.pin_bit_mask = 1ULL << static_cast<unsigned>(kInt);
    intCfg.mode = GPIO_MODE_INPUT;
    intCfg.pull_up_en = GPIO_PULLUP_ENABLE;
    ESP_RETURN_ON_ERROR(gpio_config(&intCfg), kTag, "Touch INT pin setup failed");

    gpio_config_t rstCfg{};
    rstCfg.pin_bit_mask = 1ULL << static_cast<unsigned>(kRst);
    rstCfg.mode = GPIO_MODE_OUTPUT;
    ESP_RETURN_ON_ERROR(gpio_config(&rstCfg), kTag, "Touch RST pin setup failed");
    gpio_set_level(kRst, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(kRst, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(kRst, 1);
    vTaskDelay(pdMS_TO_TICKS(300));  // controller boot time after reset

    // A NACK from the wrong controller is expected while auto-detecting; keep
    // the driver from reporting it as an error.
    esp_log_level_set("i2c.master", ESP_LOG_NONE);

    i2c_master_bus_config_t busCfg{};
    busCfg.i2c_port = I2C_NUM_0;
    busCfg.sda_io_num = kSda;
    busCfg.scl_io_num = kScl;
    busCfg.clk_source = I2C_CLK_SRC_DEFAULT;
    busCfg.glitch_ignore_cnt = 7;
    busCfg.flags.enable_internal_pullup = true;
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&busCfg, &gBus), kTag, "Touch I2C bus init failed");

    i2c_device_config_t devCfg{};
    devCfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    devCfg.scl_speed_hz = kI2cSpeedHz;
    devCfg.device_address = kAddrCst328;
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(gBus, &devCfg, &gDev328), kTag,
                        "CST328 device add failed");
    devCfg.device_address = kAddrCst3530;
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(gBus, &devCfg, &gDev3530), kTag,
                        "CST3530 device add failed");

    gReady = true;
    detectChip();
    if (gChip == Chip::Unknown) {
        ESP_LOGW(kTag, "No touch controller answered yet; will keep probing (BOOT button still works)");
    }
    return ESP_OK;
}

bool capTouchPressed() {
    if (!gReady) return false;
    if (gChip == Chip::Unknown) {
        const int64_t now = esp_timer_get_time();
        // Probe once a second, or immediately when the controller pulls INT low.
        if (now < gNextProbeUs && gpio_get_level(kInt) != 0) return false;
        gNextProbeUs = now + kProbeIntervalUs;
        detectChip();
        if (gChip == Chip::Unknown) return false;
    }
    bool touched = false;
    const esp_err_t result = (gChip == Chip::Cst328) ? pollCst328(touched) : pollCst3530(touched);
    if (result != ESP_OK) {
        if (++gFailures >= kReadFailuresBeforeRedetect) {
            gFailures = 0;
            if (!kForced) gChip = Chip::Unknown;
        }
        return false;
    }
    gFailures = 0;
    return touched;
}

}  // namespace waze_hud

#else  // not the Waveshare S3 board, or touch disabled in Kconfig

namespace waze_hud {
esp_err_t capTouchInit() { return ESP_OK; }
bool capTouchPressed() { return false; }
}  // namespace waze_hud

#endif
