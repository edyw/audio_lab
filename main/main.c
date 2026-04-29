#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/ringbuf.h"
#include "nvs_flash.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_a2dp_api.h"
#include "esp_avrc_api.h"
#include "driver/i2s_std.h"
#include "driver/gpio.h"
#include "esp_log.h"

#define TAG "A2DP_SINK"

#define I2S_BCK_PIN         27
#define I2S_WS_PIN          26
#define I2S_DATA_PIN        25
#define PCM5102_XSMT_PIN    32

#define RINGBUF_SIZE  (64 * 1024)   // 64KB ring buffer

static i2s_chan_handle_t tx_chan;
static RingbufHandle_t s_ringbuf = NULL;

// I2S init
static void i2s_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &tx_chan, NULL));

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(44100),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
                        I2S_DATA_BIT_WIDTH_16BIT,
                        I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = I2S_BCK_PIN,
            .ws   = I2S_WS_PIN,
            .dout = I2S_DATA_PIN,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = { 0 },
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx_chan, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(tx_chan));
}

// Mute PCM5102
static void pcm5102_mute(bool mute)
{
    gpio_set_level(PCM5102_XSMT_PIN, mute ? 0 : 1);
}

// Init PCM5102 XSMT Mute Pin via GPIO
static void pcm5102_init(void)
{
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << PCM5102_XSMT_PIN),
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);
    pcm5102_mute(true);  // start muted
}

// I2S writer task — reads from ring buffer, writes to I2S
static void i2s_task(void *arg)
{
    size_t bytes_written = 0;
    for (;;) {
        size_t item_size = 0;
        void *data = xRingbufferReceive(s_ringbuf, &item_size, portMAX_DELAY);
        if (data == NULL) continue;

        i2s_channel_write(tx_chan, data, item_size, &bytes_written, portMAX_DELAY);
        vRingbufferReturnItem(s_ringbuf, data);
    }
    // // For tracing
    // static uint32_t total_bytes = 0;
    // size_t bytes_written = 0;
    // // Silence buffer for clock keepalive
    // static int16_t silence[512] = {0};

    // for (;;) {
    //     size_t item_size = 0;
    //     void *data = xRingbufferReceive(s_ringbuf, &item_size, pdMS_TO_TICKS(10));

    //     if (data == NULL) {
    //         // No audio data — write silence to keep I2S clock running
    //         i2s_channel_write(tx_chan, silence, sizeof(silence), &bytes_written, portMAX_DELAY);
    //         continue;
    //     }

    //     esp_err_t ret = i2s_channel_write(tx_chan, data, item_size, &bytes_written, portMAX_DELAY);
    //     vRingbufferReturnItem(s_ringbuf, data);

    //     total_bytes += bytes_written;
    //     if (total_bytes % (100 * 1024) < item_size) {
    //         ESP_LOGI(TAG, "I2S written: %lu KB total, last ret=%s",
    //                  total_bytes / 1024, esp_err_to_name(ret));
    //     }
    // }
}

// A2DP data callback — just enqueue into ring buffer, never block BT stack
static void bt_a2d_data_cb(const uint8_t *data, uint32_t len)
{
    if (s_ringbuf == NULL) return;
    // // Drop data if ring buffer is full rather than blocking the BT task
    // xRingbufferSend(s_ringbuf, (void *)data, len, 0);
    BaseType_t sent = xRingbufferSend(s_ringbuf, (void *)data, len, 0);
    if (sent != pdTRUE) {
        ESP_LOGW(TAG, "Ringbuf full, dropped %lu bytes", len);
    }
}

// A2DP event callback
static void bt_a2d_cb(esp_a2d_cb_event_t event, esp_a2d_cb_param_t *param)
{
    switch (event) {
    case ESP_A2D_CONNECTION_STATE_EVT:
        ESP_LOGI(TAG, "A2DP conn state: %s",
            param->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTED
                ? "Connected" : "Disconnected");
        break;
    case ESP_A2D_AUDIO_STATE_EVT:
        ESP_LOGI(TAG, "A2DP audio state: %s",
            param->audio_stat.state == ESP_A2D_AUDIO_STATE_STARTED
                ? "Started" : "Stopped");
        if (param->audio_stat.state == ESP_A2D_AUDIO_STATE_STARTED) {
            vTaskDelay(pdMS_TO_TICKS(100)); // let I2S clock stabilize first
            pcm5102_mute(false);
            ESP_LOGI(TAG, "Unmuted");
        } else {
            pcm5102_mute(true);
            ESP_LOGI(TAG, "Muted");
        }
        break;
    case ESP_A2D_AUDIO_CFG_EVT:
        ESP_LOGI(TAG, "A2DP audio codec configured");
        break;
    default:
        break;
    }
}

// GAP callback
static void bt_gap_cb(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param)
{
    if (event == ESP_BT_GAP_AUTH_CMPL_EVT &&
        param->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS) {
        ESP_LOGI(TAG, "Auth success: %s", param->auth_cmpl.device_name);
    }
}

void app_main(void)
{
    esp_err_t err;

    // 1. NVS
    err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    ESP_LOGI(TAG, "NVS init done");

    // 2. Ring buffer
    s_ringbuf = xRingbufferCreate(RINGBUF_SIZE, RINGBUF_TYPE_BYTEBUF);
    assert(s_ringbuf != NULL);

    // 3. XSMT and I2S
    pcm5102_init(); 
    i2s_init();
    ESP_LOGI(TAG, "I2S init done");

    // 4. I2S writer task — pin to core 1, away from BT stack on core 0
    xTaskCreatePinnedToCore(i2s_task, "i2s_task", 4096, NULL, 5, NULL, 1);

    // 5. BLE memory release before BT init
    ESP_ERROR_CHECK(esp_bt_controller_mem_release(ESP_BT_MODE_BLE));

    // 6. BT controller — sdkconfig already sets BR/EDR only, no manual mode override needed
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    err = esp_bt_controller_init(&bt_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Controller init failed: %s", esp_err_to_name(err));
        return;
    }
    err = esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Controller enable failed: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "BT controller enabled");

    // 7. Bluedroid
    err = esp_bluedroid_init();
    if (err != ESP_OK) { ESP_LOGE(TAG, "Bluedroid init failed: %s", esp_err_to_name(err)); return; }
    err = esp_bluedroid_enable();
    if (err != ESP_OK) { ESP_LOGE(TAG, "Bluedroid enable failed: %s", esp_err_to_name(err)); return; }
    ESP_LOGI(TAG, "Bluedroid enabled");

    // 8. GAP
    ESP_ERROR_CHECK(esp_bt_gap_set_device_name("ESP32 Speaker"));
    ESP_ERROR_CHECK(esp_bt_gap_register_callback(bt_gap_cb));
    ESP_ERROR_CHECK(esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE));

    // 9. AVRC target — prevents "AVRC not Init" warning and stops phone from cutting stream
    ESP_ERROR_CHECK(esp_avrc_tg_init());

    // 10. A2DP sink
    ESP_ERROR_CHECK(esp_a2d_register_callback(bt_a2d_cb));
    ESP_ERROR_CHECK(esp_a2d_sink_register_data_callback(bt_a2d_data_cb));
    ESP_ERROR_CHECK(esp_a2d_sink_init());

    ESP_LOGI(TAG, "A2DP Sink ready. Connect your phone and play Spotify!");
}