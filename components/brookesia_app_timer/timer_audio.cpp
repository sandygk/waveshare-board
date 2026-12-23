#include "timer_audio.hpp"

#include <atomic>
#include <cstdint>
#include "bsp/esp-bsp.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "es8311_codec.h"
#include "system_volume.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "timer_chime.hpp"

using esp_brookesia::apps::timer::CHIME_FADE_SAMPLES;
using esp_brookesia::apps::timer::ChimeSynth;
using esp_brookesia::apps::timer::chime_fade_gain;

namespace {

const char *TAG = "TimerChime";

// 16 ms of sound per write. The I2S channel keeps 3 DMA buffers of 256 frames (1.5 KB, 48 ms), enough to
// ride over a busy moment of the video tasks without a gap.
constexpr int BLOCK = 256;
constexpr int DMA_DESCS = 3;
constexpr int DMA_FRAMES = 256;
constexpr int VOLUME = 70;  // codec output, 0..100 (Waveshare's examples use 60 to 85)
constexpr uint32_t TASK_STACK = 6144;
constexpr UBaseType_t TASK_PRIO = 6;  // above the video tasks (3 and 5), so the sound never stalls
constexpr uint32_t RELEASE_WAIT_MS = 1000;

struct Audio {
    i2s_chan_handle_t tx = nullptr;
    const audio_codec_data_if_t *data_if = nullptr;
    const audio_codec_ctrl_if_t *ctrl_if = nullptr;
    const audio_codec_gpio_if_t *gpio_if = nullptr;
    const audio_codec_if_t *codec_if = nullptr;
    esp_codec_dev_handle_t dev = nullptr;
    bool open = false;
    uint32_t volume_seen = SYSTEM_VOLUME_NOT_SENT;
};

std::atomic<bool> s_stop{false};
std::atomic<bool> s_done{false};
TaskHandle_t s_task = nullptr;

void audio_close(Audio &a)
{
    if (a.open) {
        esp_codec_dev_close(a.dev);  // also turns the speaker amplifier off
        a.open = false;
    }
    if (a.dev != nullptr) {
        esp_codec_dev_delete(a.dev);
        a.dev = nullptr;
    }
    if (a.codec_if != nullptr) {
        audio_codec_delete_codec_if(a.codec_if);
        a.codec_if = nullptr;
    }
    if (a.ctrl_if != nullptr) {
        audio_codec_delete_ctrl_if(a.ctrl_if);
        a.ctrl_if = nullptr;
    }
    if (a.gpio_if != nullptr) {
        audio_codec_delete_gpio_if(a.gpio_if);
        a.gpio_if = nullptr;
    }
    if (a.data_if != nullptr) {
        audio_codec_delete_data_if(a.data_if);
        a.data_if = nullptr;
    }
    if (a.tx != nullptr) {
        i2s_channel_disable(a.tx);
        i2s_del_channel(a.tx);
        a.tx = nullptr;
    }
}

// The BSP's speaker setup (bsp_audio_codec_speaker_init) with a transmit only channel and small DMA
// buffers, made here so that all of it can be released again; the BSP keeps its channels for good.
bool audio_open(Audio &a)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG((i2s_port_t)CONFIG_BSP_I2S_NUM, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    chan_cfg.dma_desc_num = DMA_DESCS;
    chan_cfg.dma_frame_num = DMA_FRAMES;
    if (i2s_new_channel(&chan_cfg, &a.tx, nullptr) != ESP_OK) {
        ESP_LOGW(TAG, "No I2S channel");
        return false;
    }
    i2s_std_config_t std_cfg = {};
    std_cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(ChimeSynth::RATE);
    std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
    std_cfg.gpio_cfg.mclk = BSP_I2S_MCLK;
    std_cfg.gpio_cfg.bclk = BSP_I2S_SCLK;
    std_cfg.gpio_cfg.ws = BSP_I2S_LCLK;
    std_cfg.gpio_cfg.dout = BSP_I2S_DOUT;
    std_cfg.gpio_cfg.din = I2S_GPIO_UNUSED;
    if ((i2s_channel_init_std_mode(a.tx, &std_cfg) != ESP_OK) || (i2s_channel_enable(a.tx) != ESP_OK)) {
        ESP_LOGW(TAG, "I2S setup failed");
        return false;
    }
    audio_codec_i2s_cfg_t i2s_cfg = {};
    i2s_cfg.port = CONFIG_BSP_I2S_NUM;
    i2s_cfg.tx_handle = a.tx;
    i2s_cfg.rx_handle = nullptr;
    a.data_if = audio_codec_new_i2s_data(&i2s_cfg);
    a.gpio_if = audio_codec_new_gpio();
    audio_codec_i2c_cfg_t i2c_cfg = {};
    i2c_cfg.port = BSP_I2C_NUM;
    i2c_cfg.addr = ES8311_CODEC_DEFAULT_ADDR;
    i2c_cfg.bus_handle = bsp_i2c_get_handle();
    a.ctrl_if = audio_codec_new_i2c_ctrl(&i2c_cfg);
    if ((a.data_if == nullptr) || (a.gpio_if == nullptr) || (a.ctrl_if == nullptr)) {
        ESP_LOGW(TAG, "Codec interfaces could not be made");
        return false;
    }
    es8311_codec_cfg_t es_cfg = {};
    es_cfg.ctrl_if = a.ctrl_if;
    es_cfg.gpio_if = a.gpio_if;
    es_cfg.codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC;
    es_cfg.pa_pin = BSP_POWER_AMP_IO;
    es_cfg.pa_reverted = false;
    es_cfg.master_mode = false;
    es_cfg.use_mclk = true;
    es_cfg.digital_mic = false;
    es_cfg.invert_mclk = false;
    es_cfg.invert_sclk = false;
    es_cfg.hw_gain.pa_voltage = 5.0;
    es_cfg.hw_gain.codec_dac_voltage = 3.3;
    a.codec_if = es8311_codec_new(&es_cfg);
    if (a.codec_if == nullptr) {
        ESP_LOGW(TAG, "ES8311 did not answer");
        return false;
    }
    esp_codec_dev_cfg_t dev_cfg = {};
    dev_cfg.dev_type = ESP_CODEC_DEV_TYPE_OUT;
    dev_cfg.codec_if = a.codec_if;
    dev_cfg.data_if = a.data_if;
    a.dev = esp_codec_dev_new(&dev_cfg);
    if (a.dev == nullptr) {
        return false;
    }
    esp_codec_dev_sample_info_t fs = {};
    fs.bits_per_sample = 16;
    fs.channel = 1;
    fs.sample_rate = ChimeSynth::RATE;
    if (esp_codec_dev_open(a.dev, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "Codec open failed");
        return false;
    }
    a.open = true;
    // VOLUME is the chime's 100 %: the system volume (the control panel) takes it down from there.
    a.volume_seen = SYSTEM_VOLUME_NOT_SENT;
    system_volume_apply(a.dev, VOLUME, &a.volume_seen);
    return true;
}

void chime_task(void *arg)
{
    (void)arg;
    Audio a;
    size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (audio_open(a)) {
        ESP_LOGI(TAG, "Ringing (audio takes %d bytes of internal RAM)",
                 (int)before - (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        ChimeSynth synth;
        int16_t buf[BLOCK];
        int fade = -1;
        while (true) {
            synth.render(buf, BLOCK);
            if (s_stop.load() && (fade < 0)) {
                fade = 0;
            }
            if (fade >= 0) {
                for (int i = 0; i < BLOCK; i++) {
                    buf[i] = (int16_t)(buf[i] * chime_fade_gain(fade + i));
                }
                fade += BLOCK;
            }
            // The control panel's volume, live while its slider moves.
            system_volume_apply(a.dev, VOLUME, &a.volume_seen);
            if (esp_codec_dev_write(a.dev, buf, sizeof(buf)) != ESP_CODEC_DEV_OK) {
                ESP_LOGW(TAG, "Write failed, stopping");
                break;
            }
            if (fade >= CHIME_FADE_SAMPLES) {
                break;
            }
        }
        ESP_LOGI(TAG, "Stopped after %.1f s", (double)synth.samples() / ChimeSynth::RATE);
    } else {
        ESP_LOGW(TAG, "No sound: the codec could not be set up");
    }
    audio_close(a);
    s_done.store(true);
    // The LVGL task deletes this task (timer_chime_poll), since a task made with its stack in PSRAM is
    // deleted with vTaskDeleteWithCaps from outside.
    vTaskSuspend(nullptr);
}

} // namespace

bool timer_chime_poll(void)
{
    if ((s_task != nullptr) && s_done.load()) {
        vTaskDeleteWithCaps(s_task);
        s_task = nullptr;
    }
    return s_task != nullptr;
}

void timer_chime_start(void)
{
    if (timer_chime_poll()) {
        return;  // already ringing (or still stopping)
    }
    s_stop.store(false);
    s_done.store(false);
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(chime_task, "timer_chime", TASK_STACK, nullptr, TASK_PRIO, &s_task,
                    tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        ok = xTaskCreatePinnedToCoreWithCaps(chime_task, "timer_chime", TASK_STACK, nullptr, TASK_PRIO, &s_task,
                                             tskNO_AFFINITY, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    if (ok != pdPASS) {
        s_task = nullptr;
        ESP_LOGW(TAG, "No memory for the chime task");
    }
}

void timer_chime_stop(void)
{
    s_stop.store(true);
}

void timer_chime_release(void)
{
    timer_chime_stop();
    for (uint32_t waited = 0; (s_task != nullptr) && !s_done.load() && (waited < RELEASE_WAIT_MS); waited += 10) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (timer_chime_poll()) {
        ESP_LOGW(TAG, "The chime task did not finish in %u ms", (unsigned)RELEASE_WAIT_MS);
    }
}
