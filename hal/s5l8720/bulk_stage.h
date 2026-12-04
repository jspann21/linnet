#ifndef LINNET_N58_BULK_STAGE_H
#define LINNET_N58_BULK_STAGE_H
#include <stdbool.h>
#include <stdint.h>
#include "boot/include/sha256.h"
enum {LN_N58_BULK_CONTEXT=160,LN_N58_BULK_BEGIN_BYTES=256,LN_N58_BULK_PACKET_BYTES=65536,LN_N58_BULK_HEADER=32,LN_N58_BULK_DATA=65504};
enum ln_n58_bulk_phase {LN_N58_BULK_IDLE,LN_N58_BULK_RECEIVING,LN_N58_BULK_COMPLETE,LN_N58_BULK_CONSUMED,LN_N58_BULK_FAILED};
struct ln_n58_bulk_owner {
 uint8_t *stage;uint32_t capacity,phase,error,size,received,expected_crc,crc;
 uint8_t context[LN_N58_BULK_CONTEXT],nonce[16],sha[32];struct ln_sha256 rolling;
};
bool ln_n58_bulk_init(struct ln_n58_bulk_owner *,uint8_t *,uint32_t);
bool ln_n58_bulk_begin(struct ln_n58_bulk_owner *,const uint8_t[256],const uint8_t[LN_N58_BULK_CONTEXT],bool);
bool ln_n58_bulk_append(struct ln_n58_bulk_owner *,const uint8_t[65536],uint32_t,const uint8_t[LN_N58_BULK_CONTEXT],bool);
bool ln_n58_bulk_status(const struct ln_n58_bulk_owner *,const uint8_t[LN_N58_BULK_CONTEXT],bool,uint8_t[256]);
bool ln_n58_bulk_consume(struct ln_n58_bulk_owner *,const uint8_t[16],uint32_t,const uint8_t[32],const uint8_t[LN_N58_BULK_CONTEXT],bool,
 bool (*)(void *,const uint8_t *,uint32_t),void *,void (*)(void *));
#endif
