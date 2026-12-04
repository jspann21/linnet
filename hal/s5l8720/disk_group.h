#pragma once
#include <stdbool.h>
#include <stdint.h>

/* sector is relative to the exposed disk, in 512-byte units. A successful
 * begin retains the complete immutable buffer until a terminal result. */
bool ln_n58_recovery_os_group_begin(uint64_t sector,const uint8_t *payload,
    const uint8_t sha256[32],const uint8_t context[116],const uint8_t nonce[16]);
bool ln_n58_recovery_os_group_geometry(uint32_t *first_page);
/* 0 idle, 1 active, 2 durable, 3 uncertain, 4 safely declined. */
unsigned ln_n58_recovery_os_group_result(void);
/* Call for every accepted ATA WRITE before modifying the medium. Sector and
 * count are in 512-byte units. Only identical, durable whole pages match. */
bool ln_n58_disk_group_matches(uint64_t sector,uint32_t count,const void *data);
