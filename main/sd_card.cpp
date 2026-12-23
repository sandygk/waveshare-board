#include "sd_card.hpp"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "diskio_sdmmc.h"
#include "ff.h"
#include "nvs.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *SD_TAG = "SDCard";
static sdmmc_card_t *sd_card = nullptr;

static const char *SD_WIPE_NVS_NAMESPACE = "sdcard";
static const char *SD_WIPE_NVS_KEY = "wiped_once";
static const char *SD_WIPE_APPROVED_NAME = "SDU1";
static constexpr uint64_t SD_WIPE_MIN_MB = 59000;
static constexpr uint64_t SD_WIPE_MAX_MB = 61000;
static const char *SD_WIPE_NEW_LABEL = "ESP32";

static esp_err_t sd_mount(bool format_if_mount_failed)
{
    esp_vfs_fat_sdmmc_mount_config_t mount_config = {};
    mount_config.format_if_mount_failed = format_if_mount_failed;
    mount_config.max_files = 5;
    mount_config.allocation_unit_size = 16 * 1024;

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    sdmmc_slot_config_t slot_config = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_config.clk = BSP_SD_CLK;
    slot_config.cmd = BSP_SD_CMD;
    slot_config.d0 = BSP_SD_D0;
    slot_config.d1 = GPIO_NUM_NC;
    slot_config.d2 = GPIO_NUM_NC;
    slot_config.d3 = GPIO_NUM_NC;
    slot_config.d4 = GPIO_NUM_NC;
    slot_config.d5 = GPIO_NUM_NC;
    slot_config.d6 = GPIO_NUM_NC;
    slot_config.d7 = GPIO_NUM_NC;
    slot_config.cd = SDMMC_SLOT_NO_CD;
    slot_config.wp = SDMMC_SLOT_NO_WP;
    slot_config.width = 1;

    return esp_vfs_fat_sdmmc_mount(BSP_SD_MOUNT_POINT, &host, &slot_config, &mount_config, &sd_card);
}

static bool sd_root_is_empty(void)
{
    DIR *dir = opendir(BSP_SD_MOUNT_POINT);
    if (dir == nullptr) {
        return false;
    }
    bool empty = (readdir(dir) == nullptr);
    closedir(dir);
    return empty;
}

static uint64_t sd_card_mb(void)
{
    return (uint64_t)sd_card->csd.capacity * sd_card->csd.sector_size / (1024 * 1024);
}

static void sd_log_size(const char *state)
{
    uint64_t total_bytes = 0;
    uint64_t free_bytes = 0;
    esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total_bytes, &free_bytes);
    ESP_LOGI(SD_TAG, "SD card %s at %s: \"%s\", card %llu MB, FAT volume %llu MB, %llu MB free",
             state, BSP_SD_MOUNT_POINT, sd_card->cid.name,
             (unsigned long long)sd_card_mb(),
             (unsigned long long)(total_bytes / (1024 * 1024)),
             (unsigned long long)(free_bytes / (1024 * 1024)));
}

static bool sd_drive(char drv[3])
{
    BYTE pdrv = ff_diskio_get_pdrv_card(sd_card);
    if (pdrv == 0xff) {
        return false;
    }
    drv[0] = (char)('0' + pdrv);
    drv[1] = ':';
    drv[2] = 0;
    return true;
}

static esp_err_t sd_wipe_read_flag(bool *wiped)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open(SD_WIPE_NVS_NAMESPACE, NVS_READONLY, &handle);
    if (ret == ESP_ERR_NVS_NOT_FOUND) {
        *wiped = false;
        return ESP_OK;
    }
    if (ret != ESP_OK) {
        return ret;
    }
    uint8_t value = 0;
    ret = nvs_get_u8(handle, SD_WIPE_NVS_KEY, &value);
    nvs_close(handle);
    if (ret == ESP_ERR_NVS_NOT_FOUND) {
        *wiped = false;
        return ESP_OK;
    }
    *wiped = true;
    return ret;
}

static esp_err_t sd_wipe_write_flag(void)
{
    nvs_handle_t handle;
    esp_err_t ret = nvs_open(SD_WIPE_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = nvs_set_u8(handle, SD_WIPE_NVS_KEY, 1);
    if (ret == ESP_OK) {
        ret = nvs_commit(handle);
    }
    nvs_close(handle);
    return ret;
}

static void sd_make_dir(const char *path)
{
    if ((mkdir(path, 0775) == 0) || (errno == EEXIST)) {
        ESP_LOGI(SD_TAG, "One time wipe: folder %s ready", path);
    } else {
        ESP_LOGE(SD_TAG, "One time wipe: create %s failed (errno %d)", path, errno);
    }
}

static void sd_wipe_once_if_approved(void)
{
    bool wiped = false;
    esp_err_t ret = sd_wipe_read_flag(&wiped);
    if (ret != ESP_OK) {
        ESP_LOGW(SD_TAG, "One time wipe: skipped, could not read NVS %s/%s: %s (0x%x)",
                 SD_WIPE_NVS_NAMESPACE, SD_WIPE_NVS_KEY, esp_err_to_name(ret), ret);
        return;
    }
    if (wiped) {
        ESP_LOGI(SD_TAG, "One time wipe: skipped, already done (NVS %s/%s is set)",
                 SD_WIPE_NVS_NAMESPACE, SD_WIPE_NVS_KEY);
        return;
    }

    char drv[3];
    if (!sd_drive(drv)) {
        ESP_LOGW(SD_TAG, "One time wipe: skipped, FAT drive of the card not found");
        return;
    }
    char card_name[16] = {};
    memcpy(card_name, sd_card->cid.name, sizeof(sd_card->cid.name));
    for (int i = (int)strlen(card_name) - 1; (i >= 0) && (card_name[i] == ' '); i--) {
        card_name[i] = '\0';
    }
    uint64_t card_mb = sd_card_mb();
    bool name_matches = (strcmp(card_name, SD_WIPE_APPROVED_NAME) == 0);
    bool size_matches = (card_mb >= SD_WIPE_MIN_MB) && (card_mb <= SD_WIPE_MAX_MB);
    if (!name_matches || !size_matches) {
        ESP_LOGI(SD_TAG, "One time wipe: skipped, card does not match (card name \"%s\", %llu MB; approved card is "
                 "card name \"%s\", %llu to %llu MB), card left untouched", card_name, (unsigned long long)card_mb,
                 SD_WIPE_APPROVED_NAME, (unsigned long long)SD_WIPE_MIN_MB, (unsigned long long)SD_WIPE_MAX_MB);
        return;
    }
    struct stat st_videos = {};
    struct stat st_pictures = {};
    if ((stat(BSP_SD_MOUNT_POINT "/videos", &st_videos) == 0) && S_ISDIR(st_videos.st_mode) &&
        (stat(BSP_SD_MOUNT_POINT "/pictures", &st_pictures) == 0) && S_ISDIR(st_pictures.st_mode)) {
        ESP_LOGI(SD_TAG, "One time wipe: skipped, /sdcard/videos and /sdcard/pictures already exist");
        return;
    }

    ESP_LOGW(SD_TAG, "One time wipe: approved card found (card name \"%s\", %llu MB, NVS %s/%s not set), "
             "formatting it as FAT32", card_name, (unsigned long long)card_mb, SD_WIPE_NVS_NAMESPACE, SD_WIPE_NVS_KEY);
    esp_vfs_fat_mount_config_t format_config = {};
    format_config.format_if_mount_failed = false;
    format_config.max_files = 5;
    format_config.allocation_unit_size = 32 * 1024;
    ret = esp_vfs_fat_sdcard_format_cfg(BSP_SD_MOUNT_POINT, sd_card, &format_config);
    uint64_t total_bytes = 0;
    uint64_t free_bytes = 0;
    if (esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total_bytes, &free_bytes) != ESP_OK) {
        ESP_LOGE(SD_TAG, "One time wipe: card not mounted after the format (%s), NVS key not set, "
                 "continuing without the SD card", esp_err_to_name(ret));
        sd_card = nullptr;
        return;
    }
    if (ret != ESP_OK) {
        ESP_LOGE(SD_TAG, "One time wipe: format failed: %s (0x%x), NVS key not set", esp_err_to_name(ret), ret);
        return;
    }

    DWORD free_clusters = 0;
    FATFS *fs = nullptr;
    if ((f_getfree(drv, &free_clusters, &fs) == FR_OK) && (fs != nullptr)) {
        ESP_LOGI(SD_TAG, "One time wipe: formatted as %s, cluster %u bytes",
                 (fs->fs_type == FS_FAT32) ? "FAT32" : "FAT12/16", (unsigned)(fs->csize * sd_card->csd.sector_size));
    }
    char new_label[16];
    snprintf(new_label, sizeof(new_label), "%s%s", drv, SD_WIPE_NEW_LABEL);
    FRESULT res = f_setlabel(new_label);
    if (res == FR_OK) {
        ESP_LOGI(SD_TAG, "One time wipe: volume label set to \"%s\"", SD_WIPE_NEW_LABEL);
    } else {
        ESP_LOGW(SD_TAG, "One time wipe: set volume label failed (FatFs error %d)", res);
    }
    sd_make_dir(BSP_SD_MOUNT_POINT "/videos");
    sd_make_dir(BSP_SD_MOUNT_POINT "/pictures");

    ret = sd_wipe_write_flag();
    if (ret == ESP_OK) {
        ESP_LOGI(SD_TAG, "One time wipe: done, NVS %s/%s set so it never runs again",
                 SD_WIPE_NVS_NAMESPACE, SD_WIPE_NVS_KEY);
    } else {
        ESP_LOGE(SD_TAG, "One time wipe: set NVS %s/%s failed: %s (0x%x)",
                 SD_WIPE_NVS_NAMESPACE, SD_WIPE_NVS_KEY, esp_err_to_name(ret), ret);
    }
    sd_log_size("formatted by the one time wipe and mounted");
}

static void sd_card_task(void *arg)
{
    esp_err_t ret = sd_mount(false);
    if (ret == ESP_OK) {
        sd_log_size("mounted");
        sd_wipe_once_if_approved();
    } else if (ret == ESP_FAIL) {
        ESP_LOGW(SD_TAG, "SD card found but its filesystem did not mount, retrying with format_if_mount_failed (formats only when no FAT filesystem is found)");
        ret = sd_mount(true);
        if (ret == ESP_OK) {
            sd_log_size(sd_root_is_empty() ? "formatted and mounted" : "mounted on the second try (not formatted)");
            sd_wipe_once_if_approved();
        } else {
            ESP_LOGE(SD_TAG, "SD card format or mount failed: %s (0x%x), continuing without it",
                     esp_err_to_name(ret), ret);
        }
    } else {
        ESP_LOGW(SD_TAG, "No SD card (or it did not answer): %s (0x%x), continuing without it",
                 esp_err_to_name(ret), ret);
    }
    vTaskDelete(nullptr);
}

void sd_card_start(void)
{
    if (xTaskCreate(sd_card_task, "sd_card", 6144, nullptr, 2, nullptr) != pdPASS) {
        ESP_LOGE(SD_TAG, "Create SD card task failed, continuing without it");
    }
}
