#ifndef LINNET_N58_INSTALLATION_H
#define LINNET_N58_INSTALLATION_H
#include <stdbool.h>
#include <stdint.h>
#define LN_N58_INSTALLATION_BYTES 256u
#define LN_N58_INSTALLATION_DEVELOPMENT 1u
/* Installation binding contains no attached-unit serial, capacity or NAND map.
 * Only id and CRC may be patched in a pinned prebuilt template. The exact bound
 * artifact must then be hashed/read back separately. This descriptor is not a
 * signature, region admission, Root record or flash permission. A zero id is
 * an UNBOUND template; native writable/ordinary consumers MUST require_bound. */
struct ln_n58_installation {
    uint32_t flags;
    uint8_t id[32],boot_build[32],boot_sha256[32],apple_sha256[32];
};
bool ln_n58_installation_encode(const struct ln_n58_installation *value,bool require_bound,uint8_t out[256]);
bool ln_n58_installation_decode(const uint8_t data[256],bool require_bound,struct ln_n58_installation *value);
#endif
