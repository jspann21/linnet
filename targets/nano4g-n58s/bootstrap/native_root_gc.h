#ifndef LINNET_N58_NATIVE_ROOT_GC_H
#define LINNET_N58_NATIVE_ROOT_GC_H
#include "native_wal_mount.h"
#include "recovery_region.h"
#include "recovery_scan.h"
#include "recovery_context_scan.h"
#include "recovery_checkpoint.h"
#include "recovery_installation.h"
struct ln_n58_root_gc_work {
    _Alignas(32) uint8_t root[4096],projection[4096];
};
struct ln_n58_root_gc_proposal {
    uint8_t parent_sha256[32],sha256[32],claim[32];
    uint64_t generation;
    uint32_t epoch,victim;
    bool close,complete;
};
/* CLOSED authority has no WAL mount, DATA lease, map or INIT. It binds only
 * freshly inventoried immutable installation/Root/prefix evidence to one
 * exclusive source epoch. It never supplies physical mutation permission. */
struct ln_n58_closed_root_authority {
    struct ln_n58_recovery_source *source;
    const struct ln_n58_recovery_installation *installation;
    const struct ln_n58_recovery_region *region;
    uint32_t epoch;
    uint8_t root_sha256[32];
};
bool ln_n58_closed_root_bind(struct ln_n58_closed_root_authority *,
    struct ln_n58_recovery_source *,const struct ln_n58_recovery_installation *,
    const struct ln_n58_recovery_region *,uint32_t,struct ln_n58_root_gc_work *);
bool ln_n58_closed_root_current(const struct ln_n58_closed_root_authority *,
    unsigned required_members,unsigned required_prefix_roles,struct ln_n58_root_gc_work *);
bool ln_n58_closed_root_gc_intent(const struct ln_n58_closed_root_authority *,
    struct ln_n58_root_gc_work *,struct ln_n58_root_gc_proposal *);
bool ln_n58_closed_root_gc_close(const struct ln_n58_closed_root_authority *,
    const struct ln_n58_recovery_checkpoint *,struct ln_n58_root_gc_work *,
    struct ln_n58_root_gc_proposal *);
bool ln_n58_closed_root_gc_lineage(const struct ln_n58_closed_root_authority *,
    const uint8_t first_pristine_frame[1536],unsigned first_member,
    const uint8_t second_pristine_frame[1536],unsigned second_member,
    struct ln_n58_root_gc_work *);
/* Typed native GC root construction only. No I/O, boot-block write/erase grant,
 * prefix cache, retry, victim rebuild or completion ACK. The caller retains
 * every source and work byte exclusively until its publication has finished.
 *
 * INTENT requires the exact same independently recovered ACTIVE Root/WAL/DATA
 * mount, all3 pristine Root/map/INIT, all4 pristine authenticated boot prefixes,
 * the INS2 installation binding and a complete map-aware reclamation budget.
 * The victim comes from the planner, never a host/USB member argument. Every
 * Boot/slot/media/mount field is copied unchanged. A fresh domain-derived claim
 * joins the exact parent digest; the Root semantic identity stays unchanged.
 *
 * CLOSE requires the restored all4 prefix/region proof, all3 exact map/INIT and
 * a complete current-INTENT checkpoint audit. The existing Root publisher still
 * independently validates that audit and owns all3 publication/idle barriers.
 * No ordinary writable lifecycle may use a proposal merely because it encoded.
 * Failed output is scratch and must be discarded. No current runtime caller. */
bool ln_n58_root_gc_intent(const struct ln_n58_recovery_installation *,
    struct ln_n58_wal_mount *,const struct ln_n58_recovery_region *,
    const struct ln_n58_recovery_scan *,const struct ln_n58_context_scan *,
    struct ln_n58_root_gc_work *,struct ln_n58_root_gc_proposal *);
bool ln_n58_root_gc_close(const struct ln_n58_recovery_installation *,
    const struct ln_n58_recovery_region *,const struct ln_n58_recovery_scan *,
    const struct ln_n58_context_scan *,const struct ln_n58_recovery_checkpoint *,
    struct ln_n58_root_gc_work *,struct ln_n58_root_gc_proposal *);
#endif
