#ifndef FLASH_CATALOG_H
#define FLASH_CATALOG_H
#include <stdint.h>
#define FLASH_CATALOG_MAX 32u
#define FLASH_CATALOG_COUNT 11u
#define FC_TYPE_DAT 0u
#define FC_TYPE_BAS 1u
#define FC_TYPE_UNT 2u
#define FC_TYPE_COM 3u
typedef struct {
    const char *name;
    uint8_t type;
    const uint8_t *data;
    uint32_t len;
    uint16_t sum;
    uint32_t payload_len;
    uint16_t payload_sum;
    const char *rev;
} flash_cat_entry_t;
extern const flash_cat_entry_t flash_catalog[FLASH_CATALOG_COUNT];
#endif
