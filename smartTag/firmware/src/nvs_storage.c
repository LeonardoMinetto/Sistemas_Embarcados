#include "nvs_storage.h"

#include <errno.h>
#include <zephyr/device.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/flash_map.h>

LOG_MODULE_REGISTER(nvs_storage, LOG_LEVEL_INF);

#define NVS_PARTITION        storage_partition
#define NVS_PARTITION_DEVICE PARTITION_DEVICE(NVS_PARTITION)
#define NVS_PARTITION_OFFSET PARTITION_OFFSET(NVS_PARTITION)
#define NVS_PARTITION_SIZE   PARTITION_SIZE(NVS_PARTITION)

/*
 * Usa 8 setores de 4 KB = 32 KB dentro da storage_partition (192 KB no ESP32 4 MB),
 * garantindo espaço folgado para configuração remota + 16 impactos + 8 localizações
 * e margem para coleta de lixo (GC) do NVS.
 */
#define NVS_STORAGE_SECTOR_COUNT 8U

static struct nvs_fs s_st_nvs_fs;
static bool s_b_mounted;

int NVS_StorageInit(void)
{
    if (s_b_mounted) {
        return 0;
    }

    struct flash_pages_info st_info;
    s_st_nvs_fs.flash_device = NVS_PARTITION_DEVICE;
    if (!device_is_ready(s_st_nvs_fs.flash_device)) {
        LOG_ERR("Dispositivo flash NVS nao esta pronto");
        return -ENODEV;
    }

    s_st_nvs_fs.offset = NVS_PARTITION_OFFSET;
    int s32_rc = flash_get_page_info_by_offs(s_st_nvs_fs.flash_device,
                                             s_st_nvs_fs.offset,
                                             &st_info);
    if (s32_rc != 0) {
        LOG_ERR("Falha ao obter informacoes de pagina flash: %d", s32_rc);
        return s32_rc;
    }

    s_st_nvs_fs.sector_size = (uint16_t)st_info.size;
    uint32_t u32_max_sectors = NVS_PARTITION_SIZE / st_info.size;
    s_st_nvs_fs.sector_count = (uint16_t)((u32_max_sectors < NVS_STORAGE_SECTOR_COUNT)
                                              ? u32_max_sectors
                                              : NVS_STORAGE_SECTOR_COUNT);
    if (s_st_nvs_fs.sector_count < 2U) {
        LOG_ERR("Particao NVS insuficiente (%u setores)", (unsigned)s_st_nvs_fs.sector_count);
        return -ENOSPC;
    }

    s32_rc = nvs_mount(&s_st_nvs_fs);
    if (s32_rc != 0) {
        LOG_WRN("Falha ao montar NVS (%d); limpando particao e tentando novamente", s32_rc);
        int s32_erase_rc = flash_erase(s_st_nvs_fs.flash_device,
                                       s_st_nvs_fs.offset,
                                       (size_t)s_st_nvs_fs.sector_size *
                                           (size_t)s_st_nvs_fs.sector_count);
        if (s32_erase_rc != 0) {
            LOG_ERR("Falha ao apagar particao NVS: %d", s32_erase_rc);
            return s32_erase_rc;
        }
        s32_rc = nvs_mount(&s_st_nvs_fs);
        if (s32_rc != 0) {
            LOG_ERR("Falha ao montar NVS apos limpeza: %d", s32_rc);
            return s32_rc;
        }
    }

    s_b_mounted = true;
    LOG_INF("NVS montado em 0x%lx (%u setores de %u bytes)",
            (unsigned long)s_st_nvs_fs.offset,
            (unsigned)s_st_nvs_fs.sector_count,
            (unsigned)s_st_nvs_fs.sector_size);
    return 0;
}

struct nvs_fs *NVS_StorageGetFs(void)
{
    return s_b_mounted ? &s_st_nvs_fs : NULL;
}

ssize_t NVS_StorageWrite(uint16_t u16_id, const void *p_v_data, size_t sz_len)
{
    if (!s_b_mounted) {
        return -EACCES;
    }
    return nvs_write(&s_st_nvs_fs, u16_id, p_v_data, sz_len);
}

ssize_t NVS_StorageRead(uint16_t u16_id, void *p_v_data, size_t sz_len)
{
    if (!s_b_mounted) {
        return -EACCES;
    }
    return nvs_read(&s_st_nvs_fs, u16_id, p_v_data, sz_len);
}

int NVS_StorageDelete(uint16_t u16_id)
{
    if (!s_b_mounted) {
        return -EACCES;
    }
    return nvs_delete(&s_st_nvs_fs, u16_id);
}
