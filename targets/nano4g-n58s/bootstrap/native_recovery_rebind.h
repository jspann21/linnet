#ifndef LINNET_N58_NATIVE_RECOVERY_REBIND_H
#define LINNET_N58_NATIVE_RECOVERY_REBIND_H
#include "native_wal_relocate_map.h"
#include "recovery_region.h"
#include "recovery_map_publish.h"
#include "recovery_root_publish.h"
#include "recovery_context_scan.h"
struct ln_n58_native_rebind {
    const struct ln_n58_relocate_map *capture;
    struct ln_n58_wal_mount *mount;
    struct ln_n58_recovery_root desired;
    struct ln_n58_recovery_region region;
    struct ln_n58_recovery_scan old_maps,new_maps;
    struct ln_n58_context_scan context;
    struct ln_n58_recovery_map_publish map_publisher;
    struct ln_n58_recovery_map_work map_work;
    struct ln_n58_recovery_root_publish root_publisher;
    struct ln_n58_recovery_root_publish_work root_work;
    uint8_t old_table[LN_N58_RECOVERY_MAP_MAX],new_table[LN_N58_RECOVERY_MAP_MAX],init[4096];
    uint8_t desired_wire[4096],projection[4096],frame[1536],fragment[1404];
    uint8_t claim[32],source_sha256[32],desired_sha256[32],base_sha256[32],lease_sha256[32];
    uint32_t epoch,scan_epoch,phase,error,next,sequence;
    bool started,active,complete;
    _Alignas(32) uint8_t raw[4352],verify[4352];
};
/* Private physical owner workspace, CPU-only and disjoint from every retained
 * input and DMA allocation. Source/mount/capture are already independently
 * recovered and requalified. Own the existing raw source with NO WAL writer.
 * Fresh full prefix/Root/old-map/INIT/proposed-map inventories precede appends;
 * every secondary metadata read has two identical independent raw passes.
 * Publish all3 new maps+idle, independently inventory, then ONLY the exact
 * cloned ACTIVE Root. A final full inventory+idle verifies all3 new Roots.
 * No primary/prefix program, erase, DATA write, Boot/default/slot/INIT change,
 * pin replacement, ordinary media resume or USB-provided target exists.
 *
 * BOTH old and new R deny sets remain held. The old raw writer pin set is
 * deliberately never replaced. After complete, close this source, recover
 * all3 new Root/map/namespace, then RESTART through the existing installed
 * startup before admitting an ordinary writer. The reset rebuilds the normal
 * pin owner from the new authoritative Root. Never open a media lease here.
 * Unknown completion quarantines the source and workspace until reset.
 * ZERO once per operation; the physical claim consumes its epoch on begin. */
bool ln_n58_volume_raw_rebind_begin(const struct ln_n58_relocate_map *,struct ln_n58_native_rebind *);
bool ln_n58_volume_raw_rebind_poll(struct ln_n58_native_rebind *);
bool ln_n58_volume_raw_rebind_complete(const struct ln_n58_native_rebind *);
#endif
