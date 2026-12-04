#ifndef LINNET_N58_INITIAL_POOL_H
#define LINNET_N58_INITIAL_POOL_H
#include "native_wal_publish.h"
#include "recovery_root_scan.h"
enum ln_n58_initial_pool_phase {
    LN_N58_INITIAL_POOL_INVENTORY=1,LN_N58_INITIAL_POOL_ERASE=2,
    LN_N58_INITIAL_POOL_VERIFY=3,LN_N58_INITIAL_POOL_IDLE=4,
    LN_N58_INITIAL_POOL_DONE=5,LN_N58_INITIAL_POOL_FAILED=6
};
struct ln_n58_initial_pool {
    struct ln_n58_wal_writer *writer;
    const uint8_t *init;
    uint8_t *raw;
    uint32_t epoch,phase,error,units,bytes,next,pass,erased,used[3];
    bool active,complete,unsafe_latched;
};
/* INITIAL-only pool dissolution; no acknowledged DATA/HEAD is possible in this
 * persistent ownership phase. Begin requires a completed, freshly released
 * native rollback audit, then fresh all3-pristine Root/map/INIT and exact R
 * admission by the native caller. The source/writer binding independently
 * derives all INIT units and whole-R pins; ACTIVE and boot zero cannot bind.
 * No host vector, saved free list, status boolean or unqualified profile grants
 * erasure. The exact FAT/R check must already have completed in the native
 * recovery owner; this component never releases that owner or enters Apple.
 * Each boot member must retain a CLOSED attempt plus an interrupted-copy repair
 * row before any metadata erasure. Lack of this reserve refuses cleanup.
 *
 * Read EVERY INIT page before first erase. Any non-FF DATA refuses the whole
 * attempt before erasure; DATA units are never erased. Only nonblank metadata
 * units may be erased, once each. Independently reread the ENTIRE private pool
 * twice after the last erase and require full physical FF plus final idle.
 * An interruption requires a new complete native audit and source lifetime.
 * One step issues at most one physical read/erase. Any uncertainty quarantines
 * writer/source and scratch until reset; known failure consumes this attempt.
 * Complete means pool FF only, never CLOSED, pin release or a durable OS ACK.
 * Retain all disjoint inputs/raw4352 and writer; ZERO once after reset. */
bool ln_n58_initial_pool_begin(struct ln_n58_initial_pool *pool,
    struct ln_n58_wal_writer *writer,const struct ln_n58_recovery_root_scan *root,
    const uint8_t init[4096],const uint8_t *map,unsigned map_bytes,uint8_t raw[4352]);
bool ln_n58_initial_pool_step(struct ln_n58_initial_pool *pool,uint32_t epoch);
#endif
