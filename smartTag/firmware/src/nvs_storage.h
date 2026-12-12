#ifndef NVS_STORAGE_H
#define NVS_STORAGE_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <zephyr/kvss/nvs.h>

#ifdef __cplusplus
extern "C" {
#endif

/* IDs reservados no NVS Zephyr (storage_partition) */
#define SMARTTAG_NVS_ID_REMOTE_CONFIG        0x0001U

#define SMARTTAG_NVS_ID_IMPACT_META          0x0100U
#define SMARTTAG_NVS_ID_IMPACT_SLOT_BASE     0x0101U /* 16 slots: 0x0101..0x0110 */

#define SMARTTAG_NVS_ID_LOCATION_META        0x0200U
#define SMARTTAG_NVS_ID_LOCATION_SLOT_BASE   0x0201U /* 8 slots:  0x0201..0x0208 */

/* Monta a partição NVS na flash do ESP32 (storage_partition). */
int NVS_StorageInit(void);

/* Retorna o ponteiro para o sistema de arquivos NVS montado, ou NULL se não inicializado. */
struct nvs_fs *NVS_StorageGetFs(void);

/* Escreve um registro no NVS (retorna >= 0 bytes escritos ou -errno). */
ssize_t NVS_StorageWrite(uint16_t u16_id, const void *p_v_data, size_t sz_len);

/* Lê um registro do NVS (retorna >= 0 bytes lidos, -ENOENT se ausente, ou -errno). */
ssize_t NVS_StorageRead(uint16_t u16_id, void *p_v_data, size_t sz_len);

/* Remove um registro do NVS (retorna 0 ou -errno). */
int NVS_StorageDelete(uint16_t u16_id);

#ifdef __cplusplus
}
#endif

#endif /* NVS_STORAGE_H */
