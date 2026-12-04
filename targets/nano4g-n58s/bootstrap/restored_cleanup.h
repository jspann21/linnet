#ifndef LINNET_N58_RESTORED_CLEANUP_H
#define LINNET_N58_RESTORED_CLEANUP_H
#include <stdbool.h>
#include <stdint.h>
bool ln_n58_restored_binding(unsigned chip,unsigned stride,unsigned bank,unsigned row);
bool ln_n58_restored_frame(unsigned bank,const uint8_t frame[1536]);
bool ln_n58_restored_digest(unsigned bank,const uint8_t digest[32]);
#endif
