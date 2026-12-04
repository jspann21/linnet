#ifndef LINNET_N58_NATIVE_WAL_RELOCATE_MAP_H
#define LINNET_N58_NATIVE_WAL_RELOCATE_MAP_H
#include "native_wal_files.h"
#include "boot/include/sha256.h"
struct ln_n58_relocate_map {
    struct ln_n58_wal_files *files;
    struct ln_n58_wal_io *io;
    struct ln_n58_wal_mount *mount;
    struct ln_n58_recovery_source *source;
    struct ln_n58_recovery_policy policy;
    struct ln_n58_recovery_reference reference;
    struct ln_n58_recovery_pins pins;
    struct ln_n58_wal_baseline_work baseline_work;
    struct ln_n58_wal_baseline baseline;
    struct ln_sha256 hash;
    struct ln_n58_recovery_slice slices[512];
    uint32_t logical_pages[512];
    uint8_t root_sha256[32],base_sha256[32],evidence_sha256[32];
    uint8_t published_base_sha256[32],published_lease_sha256[32];
    uint8_t validated_lease_sha256[32];
    uint64_t published_lease_number;
    uint32_t epoch,capture_epoch,index,logical_group,virtual_group,bytes;
    uint32_t refresh_epoch;
    int error;
    bool started,active,pending,complete,retired,requalified,refreshed;
    _Alignas(32) uint8_t readback[4096],table[132u+12u*512u];
};
/* Read-only canonical R capture AFTER a complete drain, full fresh recovery,
 * new lease and fresh canonical system-file/chain proof. Require zero overlay
 * DATA and zero legacy logs, all3 current BASE/lease/HEAD/Root proof. Derive
 * every source LPN from the actual FAT reader's completed cluster, then the
 * current validated closed BASE lookup; require ONE logical and virtual group.
 * Full file SHA equals immutable Root R before encoding the proposed map.
 * Decode unchanged BASE/overlay under the new pin set as well as the old set.
 * This does not register/release pins, publish a map/Root or grant raw IO.
 * Hold both physical deny sets until all3 new map fragments and then the new
 * Root are independently published and fully recovered. Old physical R must
 * survive every earlier cut. No generic OPEN-map replacement is supplied. */
/* As with native_files, the caller also drives the existing native IO/backend
 * between these bounded FAT polls; no second block owner is opened here. */
bool ln_n58_relocate_map_begin(struct ln_n58_relocate_map *,struct ln_n58_wal_files *,struct ln_n58_wal_io *);
void ln_n58_relocate_map_poll(struct ln_n58_relocate_map *);
/* Retained read-only proof check, also after the ordinary IO wrapper retires.
 * Requires the SAME fully admitted current mount/source/Root/BASE epoch. This
 * never registers pins or permits a map/Root program. */
bool ln_n58_relocate_map_valid(const struct ln_n58_relocate_map *);
/* Complete FAT capture is not a current Root-publication grant. Retire only
 * at the exact idle read boundary, then unbind the writer/source and perform
 * full namespace recovery under a higher epoch, WITHOUT publishing another
 * lease. Requalify requires the exact physically published lease/BASE saved
 * at capture, all3 fresh metadata proofs, unchanged Root and every closed
 * physical R tuple; unchanged BASE must again admit the new pins. Only then
 * can map_valid admit publication. Neither step supplies raw IO authority. */
bool ln_n58_relocate_map_retire(struct ln_n58_relocate_map *);
bool ln_n58_relocate_map_requalify(struct ln_n58_relocate_map *,struct ln_n58_wal_mount *);
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
/* A corrected, complete BASE may qualify only for one ordinary metadata
 * checkpoint. The owner must verify the prepared snapshot is byte-identical,
 * exclude BOTH pin sets from its targets, retain its exact child lease digest
 * and independently recover it. No map/Root grant is supplied by eligibility.
 * Refreshed requalification requires that exact immediate child, a strictly
 * later epoch, pristine metadata and all original Root/BASE/R tuple proofs. */
bool ln_n58_relocate_map_refresh_eligible(struct ln_n58_relocate_map *,struct ln_n58_wal_mount *);
bool ln_n58_relocate_map_requalify_refreshed(struct ln_n58_relocate_map *,
    struct ln_n58_wal_mount *,const uint8_t child_sha256[32],uint32_t publication_epoch);
#endif
#endif
