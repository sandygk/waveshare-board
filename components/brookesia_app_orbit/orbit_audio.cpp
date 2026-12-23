#include "orbit_audio.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include "bsp/esp-bsp.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "es8311_codec.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "orbit_sound.hpp"
#include "system_volume.hpp"

using namespace orbit;

namespace {

const char *TAG = "OrbitAudio";

// 256 samples (11.6 ms) a write; the I2S channel keeps 4 DMA buffers of 256 frames (46 ms), which covers a card
// read of the next 2 KB of music (186 ms of it) without a gap.
constexpr int BLOCK = 256;
constexpr int DMA_DESCS = 4;
constexpr int DMA_FRAMES = 256;
constexpr size_t READ_BYTES = 2048;
constexpr uint32_t TASK_STACK = 6144;
constexpr UBaseType_t TASK_PRIO = 6;
constexpr uint32_t RELEASE_WAIT_MS = 1000;

struct Codec {
    i2s_chan_handle_t tx = nullptr;
    const audio_codec_data_if_t *data_if = nullptr;
    const audio_codec_ctrl_if_t *ctrl_if = nullptr;
    const audio_codec_gpio_if_t *gpio_if = nullptr;
    const audio_codec_if_t *codec_if = nullptr;
    esp_codec_dev_handle_t dev = nullptr;
    bool open = false;
    uint32_t volume_seen = SYSTEM_VOLUME_NOT_SENT;
};

struct Shared {
    const uint8_t *jump = nullptr;
    size_t jump_len = 0;
    const uint8_t *death = nullptr;
    size_t death_len = 0;
    std::atomic<uint32_t> jump_seq{0};
    std::atomic<uint32_t> jump_pitch{65536};   // Q16
    std::atomic<uint32_t> death_seq{0};
    std::atomic<uint32_t> death_pitch{65536};
    std::atomic<bool> stop{false};
    std::atomic<bool> done{false};
    // Where the music was when the task last stopped (a mute), for the next start.
    long song_offset = 0;
    Adpcm song_state;
    bool muted = true;
};

Shared s_shared;
TaskHandle_t s_task = nullptr;

void codec_close(Codec &a)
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

// The Timer's speaker setup (timer_audio.cpp) at 22050 Hz: a transmit only channel and small DMA buffers, all of
// it released again when the task ends.
bool codec_open(Codec &a)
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
    std_cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_RATE);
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
    fs.sample_rate = AUDIO_RATE;
    if (esp_codec_dev_open(a.dev, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "Codec open failed");
        return false;
    }
    a.open = true;
    // CODEC_VOLUME is Orbit's 100 %: the system volume (the control panel) takes it down from there.
    a.volume_seen = SYSTEM_VOLUME_NOT_SENT;
    system_volume_apply(a.dev, CODEC_VOLUME, &a.volume_seen);
    return true;
}

// The music file, read in 2 KB blocks; it starts over at its end.
struct Song {
    FILE *f = nullptr;
    uint8_t *buf = nullptr;
    size_t have = 0;
    size_t used = 0;
    long data_end = 0;
    MusicStream stream;

    bool open(long offset, const Adpcm &state)
    {
        f = fopen(ORBIT_SONG_PATH, "rb");
        if (f == nullptr) {
            ESP_LOGI(TAG, "No music: %s is not on the card", ORBIT_SONG_PATH);
            return false;
        }
        uint8_t head[CLIP_HEADER];
        uint32_t rate = 0, samples = 0;
        if ((fread(head, 1, sizeof(head), f) != sizeof(head)) || (memcmp(head, "ODA1", 4) != 0)) {
            ESP_LOGW(TAG, "No music: %s is not a clip", ORBIT_SONG_PATH);
            close();
            return false;
        }
        rate = read_le32(head + 4);
        samples = read_le32(head + 8);
        if ((rate != (uint32_t)AUDIO_RATE) || (samples < 2 * BLOCK)) {
            ESP_LOGW(TAG, "No music: %s is %u Hz with %u samples, not %d Hz", ORBIT_SONG_PATH, (unsigned)rate,
                     (unsigned)samples, AUDIO_RATE);
            close();
            return false;
        }
        data_end = (long)CLIP_HEADER + (long)(samples / 2);
        buf = (uint8_t *)heap_caps_malloc(READ_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (buf == nullptr) {
            close();
            return false;
        }
        if ((offset < (long)CLIP_HEADER) || (offset >= data_end)) {
            offset = CLIP_HEADER;
            stream.restart();
        } else {
            stream.set_state(state);
        }
        fseek(f, offset, SEEK_SET);
        ESP_LOGI(TAG, "Music: %.1f s from %s", (double)samples / AUDIO_RATE, ORBIT_SONG_PATH);
        return true;
    }

    // Adds the next BLOCK samples (BLOCK / 2 bytes) into mix.
    void mix(int32_t *mix_buf)
    {
        int need = BLOCK / 2;
        int at = 0;
        while (need > 0) {
            if (used >= have) {
                long pos = ftell(f);
                if (pos >= data_end) {
                    fseek(f, CLIP_HEADER, SEEK_SET);
                    stream.restart();
                    pos = CLIP_HEADER;
                }
                size_t want = READ_BYTES;
                if ((long)want > data_end - pos) {
                    want = (size_t)(data_end - pos);
                }
                have = fread(buf, 1, want, f);
                used = 0;
                if (have == 0) {
                    return;  // the card went away: silence from here
                }
            }
            int n = (int)(have - used);
            n = (n > need) ? need : n;
            stream.mix(buf + used, n, mix_buf + 2 * at);
            used += n;
            at += n;
            need -= n;
        }
    }

    long offset() const
    {
        return (f != nullptr) ? ftell(f) - (long)(have - used) : 0;
    }

    void close()
    {
        if (f != nullptr) {
            fclose(f);
            f = nullptr;
        }
        if (buf != nullptr) {
            heap_caps_free(buf);
            buf = nullptr;
        }
    }
};

float pitch_of(const std::atomic<uint32_t> &q16)
{
    return (float)q16.load() / 65536.0f;
}

void audio_task(void *arg)
{
    (void)arg;
    Shared &sh = s_shared;
    Codec codec;
    size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    if (codec_open(codec)) {
        ESP_LOGI(TAG, "Sound on (the codec takes %d bytes of internal RAM)",
                 (int)before - (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        Song song;
        bool music = song.open(sh.song_offset, sh.song_state);
        Voice jump, death;
        uint32_t jump_seen = sh.jump_seq.load();
        uint32_t death_seen = sh.death_seq.load();
        int32_t mix[BLOCK];
        int16_t pcm[BLOCK];
        while (!sh.stop.load()) {
            memset(mix, 0, sizeof(mix));
            if (music) {
                song.mix(mix);
            }
            uint32_t j = sh.jump_seq.load();
            if (j != jump_seen) {
                jump_seen = j;
                jump.play(sh.jump, sh.jump_len, pitch_of(sh.jump_pitch), JUMP_GAIN);
            }
            uint32_t d = sh.death_seq.load();
            if (d != death_seen) {
                death_seen = d;
                death.play(sh.death, sh.death_len, pitch_of(sh.death_pitch), DEATH_GAIN);
            }
            jump.mix(mix, BLOCK);
            death.mix(mix, BLOCK);
            mix_to_pcm(mix, pcm, BLOCK);
            // The control panel's volume, live while its slider moves (one atomic read when it did not).
            system_volume_apply(codec.dev, CODEC_VOLUME, &codec.volume_seen);
            if (esp_codec_dev_write(codec.dev, pcm, sizeof(pcm)) != ESP_CODEC_DEV_OK) {
                ESP_LOGW(TAG, "Write failed, the sound stops");
                break;
            }
        }
        if (music) {
            sh.song_offset = song.offset();
            sh.song_state = song.stream.state();
        }
        song.close();
    } else {
        ESP_LOGW(TAG, "No sound: the codec could not be set up");
    }
    codec_close(codec);
    sh.done.store(true);
    // The LVGL task deletes this task (orbit_audio_poll): a task with its stack in PSRAM is deleted from outside.
    vTaskSuspend(nullptr);
}

void start_task(void)
{
    orbit_audio_poll();
    if (s_task != nullptr) {
        return;
    }
    s_shared.stop.store(false);
    s_shared.done.store(false);
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(audio_task, "orbit_audio", TASK_STACK, nullptr, TASK_PRIO, &s_task,
                    tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        s_task = nullptr;
        ESP_LOGW(TAG, "No memory for the sound task");
    }
}

void stop_task_and_wait(void)
{
    s_shared.stop.store(true);
    for (uint32_t waited = 0; (s_task != nullptr) && !s_shared.done.load() && (waited < RELEASE_WAIT_MS); waited += 10) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    orbit_audio_poll();
    if (s_task != nullptr) {
        ESP_LOGW(TAG, "The sound task did not finish in %u ms", (unsigned)RELEASE_WAIT_MS);
    }
}

uint32_t q16(float pitch)
{
    return (uint32_t)(pitch * 65536.0f + 0.5f);
}

} // namespace

void orbit_audio_open(const uint8_t *jump, size_t jump_len, const uint8_t *death, size_t death_len, bool muted)
{
    s_shared.jump = jump;
    s_shared.jump_len = jump_len;
    s_shared.death = death;
    s_shared.death_len = death_len;
    s_shared.song_offset = 0;
    s_shared.song_state = Adpcm();
    s_shared.muted = muted;
    if (!muted) {
        start_task();
    }
}

void orbit_audio_jump(float pitch)
{
    if (s_shared.muted) {
        return;
    }
    s_shared.jump_pitch.store(q16(pitch));
    s_shared.jump_seq.fetch_add(1);
}

void orbit_audio_death(float pitch)
{
    if (s_shared.muted) {
        return;
    }
    s_shared.death_pitch.store(q16(pitch));
    s_shared.death_seq.fetch_add(1);
}

void orbit_audio_set_muted(bool muted)
{
    if (muted == s_shared.muted) {
        return;
    }
    s_shared.muted = muted;
    if (muted) {
        stop_task_and_wait();
    } else {
        start_task();
    }
}

void orbit_audio_poll(void)
{
    if ((s_task != nullptr) && s_shared.done.load()) {
        vTaskDeleteWithCaps(s_task);
        s_task = nullptr;
    }
}

void orbit_audio_close(void)
{
    stop_task_and_wait();
    s_shared.muted = true;
}
