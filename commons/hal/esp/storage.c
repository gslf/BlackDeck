/* ESP-IDF storage common to all boards. Each board mounts its own /sd. */
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/esp/storage.h"
#include "esp_vfs_fat.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "wear_levelling.h"

#define INT_MOUNT "/int"
#define NVS_NAMESPACE "bd"
#define NVS_CFG_KEY "cfg"

static wl_handle_t flash_wl = WL_INVALID_HANDLE;
static bool int_ok;

/* True if the internal FAT partition is mounted. */
bool hal_int_ok(void)
{
    return int_ok;
}

/* Translate a virtual path ("/sd/..." or "/int/...") into the path to hand to fopen() etc.
 * buf (n bytes) receives it. Returns buf, or NULL if the path is outside the two stores,
 * contains "..", does not fit, or its store is not mounted. */
const char *hal_fs_real(const char *vpath, char *buf, size_t n)
{
    bool sd = !strncmp(vpath, "/sd", 3) && (vpath[3] == '/' || !vpath[3]);
    bool in = !strncmp(vpath, "/int", 4) && (vpath[4] == '/' || !vpath[4]);
    if ((!sd && !in) || strstr(vpath, "..") || (sd && !hal_sd_ok()) || (in && !int_ok))
        return NULL;
    if (strlen(vpath) >= n)
        return NULL;
    strcpy(buf, vpath);
    return buf;
}

/* Size and free space in bytes of the store mounted at mount ("/sd", anything else means
 * "/int"). Returns false if that store is not available. */
bool hal_fs_usage(const char *mount, uint64_t *total, uint64_t *free_)
{
    bool sd = !strcmp(mount, "/sd");
    if ((sd && !hal_sd_ok()) || (!sd && !int_ok))
        return false;
    return esp_vfs_fat_info(sd ? SD_MOUNT : INT_MOUNT, total, free_) == ESP_OK;
}

/* Read the settings blob into buf. Fails (false) unless a blob of exactly n bytes is stored. */
bool hal_cfg_load(void *buf, size_t n)
{
    nvs_handle_t h;
    size_t len = n;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK)
        return false;
    bool ok = nvs_get_blob(h, NVS_CFG_KEY, buf, &len) == ESP_OK && len == n;
    nvs_close(h);
    return ok;
}

/* Store the n bytes at buf as the settings blob. Returns true when written and committed. */
bool hal_cfg_save(const void *buf, size_t n)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK)
        return false;
    bool ok = nvs_set_blob(h, NVS_CFG_KEY, buf, n) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

/* Bring up the NVS partition; it is erased and recreated when full or written by another
 * NVS version. */
void board_nvs_init(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
}

/* Mount the internal FAT partition at /int, formatting it on first use. */
void board_flash_mount(void)
{
    esp_vfs_fat_mount_config_t mc = { .format_if_mount_failed = true, .max_files = 6,
                                      .allocation_unit_size = 4096 };
    int_ok = esp_vfs_fat_spiflash_mount_rw_wl(INT_MOUNT, "storage", &mc, &flash_wl) == ESP_OK;
}
