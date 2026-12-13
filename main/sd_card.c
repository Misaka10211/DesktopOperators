/**
 * @file sd_card.c
 * @brief microSD over SPI3（sdspi）
 */
#include "sd_card.h"
#include "board_config.h"

#include <string.h>
#include <stdlib.h>
#include "driver/spi_master.h"
#include "driver/sdspi_host.h"
#include "esp_vfs_fat.h"
#include "esp_check.h"

static const char *TAG = "sd";

static bool          s_bus_inited;
static bool          s_ready;
static sdmmc_card_t *s_card;
static char          s_err[64] = "";

static esp_err_t sd_bus_init(void)
{
    if (s_bus_inited) {
        return ESP_OK;
    }
    spi_bus_config_t bus = {
        .mosi_io_num     = SD_PIN_MOSI,
        .miso_io_num     = SD_PIN_MISO,
        .sclk_io_num     = SD_PIN_SCLK,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = 4096,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SD_SPI_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "spi bus");
    s_bus_inited = true;
    return ESP_OK;
}

static void set_err(const char *prefix, esp_err_t err)
{
    snprintf(s_err, sizeof(s_err), "%s: %s", prefix, esp_err_to_name(err));
    ESP_LOGE(TAG, "%s", s_err);
}

esp_err_t sd_card_init_only(sdmmc_card_t **out_card)
{
    ESP_RETURN_ON_FALSE(out_card, ESP_ERR_INVALID_ARG, TAG, "arg");
    if (s_ready && s_card) {
        *out_card = s_card;
        return ESP_OK;
    }

    esp_err_t err = sd_bus_init();
    if (err != ESP_OK) {
        set_err("bus", err);
        return err;
    }

    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs = SD_PIN_CS;
    slot.host_id = SD_SPI_HOST;

    sdspi_dev_handle_t handle;
    err = sdspi_host_init_device(&slot, &handle);
    if (err != ESP_OK) {
        set_err("sdspi dev", err);
        return err;
    }

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = handle;
    host.max_freq_khz = SD_SPI_FREQ_KHZ;

    sdmmc_card_t *card = calloc(1, sizeof(sdmmc_card_t));
    ESP_RETURN_ON_FALSE(card, ESP_ERR_NO_MEM, TAG, "calloc");

    err = sdmmc_card_init(&host, card);
    if (err != ESP_OK) {
        set_err("card init", err);
        free(card);
        return err;
    }

    s_card = card;
    s_ready = true;
    *out_card = card;
    ESP_LOGI(TAG, "card: %s, %llu MB, %d kHz",
             card->cid.name,
             ((uint64_t)card->csd.capacity * card->csd.sector_size) / (1024 * 1024),
             SD_SPI_FREQ_KHZ);
    return ESP_OK;
}

esp_err_t sd_card_mount(void)
{
    esp_err_t err = sd_bus_init();
    if (err != ESP_OK) {
        set_err("bus", err);
        return err;
    }

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SD_SPI_HOST;
    host.max_freq_khz = SD_SPI_FREQ_KHZ;

    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs = SD_PIN_CS;
    slot.host_id = SD_SPI_HOST;

    esp_vfs_fat_mount_config_t mcfg = {
        .format_if_mount_failed = false,
        .max_files = 8,
        .allocation_unit_size = 16 * 1024,
    };

    err = esp_vfs_fat_sdspi_mount(SD_MOUNT_POINT, &host, &slot, &mcfg, &s_card);
    if (err != ESP_OK) {
        set_err("mount", err);
        return err;
    }
    s_ready = true;
    ESP_LOGI(TAG, "mounted at %s", SD_MOUNT_POINT);
    return ESP_OK;
}

bool sd_card_is_ready(void)
{
    return s_ready;
}

const char *sd_card_last_error(void)
{
    return s_err;
}
