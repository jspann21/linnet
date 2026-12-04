#ifndef LINNET_N58_INITIAL_PARAMETERS_H
#define LINNET_N58_INITIAL_PARAMETERS_H
#include "recovery_installation.h"
#define LN_N58_INITIAL_PARAMETERS_BYTES 512u
#define LN_N58_INITIAL_PARAMETERS_INSTALLATION 104u
struct ln_n58_initial_parameters {
    struct ln_n58_recovery_installation installation;
    uint32_t current_bytes,desired_bytes,apple_bytes,os_bytes;
    uint8_t current_sha256[32],desired_sha256[32],os_sha256[32];
    bool initial_os;
};
/* Data-only preparation parameters, never device identity, physical mapping,
 * write admission or execution authority. CRC is consistency, not authenticity.
 * The private package separately pins all executable/template bytes; native
 * preparation still independently reads every file and boot prefix. Output is
 * unchanged on rejection. Require bound INS2 in every native execution path. */
bool ln_n58_initial_parameters_decode(const uint8_t wire[512],bool require_bound,
    struct ln_n58_initial_parameters *out);
#endif
