#ifndef LINNET_N58_RECOVERY_DRAIN_CONTROLLER_H
#define LINNET_N58_RECOVERY_DRAIN_CONTROLLER_H
#include "recovery_drain_stage.h"
#include "recovery_drain_terminal2.h"
#include "boot/include/sha256.h"

struct ln_n58_drain_controller_work {
    struct ln_n58_drain_terminal2_work terminal;
    struct ln_n58_drain_plan_view view;
    struct ln_n58_drain_stage_plan stage;
    uint8_t expanded[LN_N58_PLAN_EXPANDED_MAX];
    uint8_t records[LN_N58_DRAIN_LEGACY_BYTES],context[4096];
    uint8_t encoded[LN_N58_DRAIN_LEGACY_RECORDS*4352u];
    struct ln_n58_drain_stage run;
    struct ln_n58_drain_stage_work stage_io;
    struct ln_n58_wal_writer writer;
    struct ln_sha256 recovery_hash,current_hash;
    uint16_t old_group[4],current_group[4],log_group[4];
    unsigned log_pages,log_rank;
    uint16_t vfl_target[4];
    unsigned vfl_dirty;
    bool vfl_written;
    uint8_t old_page[4096],current_page[4096];
    _Alignas(32) uint8_t log_raw[4352];
    uint32_t phase,index,page;
    bool dirty,log_valid,log_written;
};

/* Reconstruct the stock controller records and their physical locations from
 * the exact plan named by the selected DRAIN Root. The owner must still prove
 * the original checkpoint, recovery data, and final free pool. */
bool ln_n58_drain_controller_prepare(const struct ln_n58_drain_reference *,const uint8_t *wire,
    const struct ln_n58_recovery_root *drain,const uint8_t context[4096],
    struct ln_n58_drain_controller_work *);
#define LN_N58_DRAIN_SAVE_OVERHEAD 7u
struct ln_n58_wal_mount;
struct ln_n58_drain_save {
    const struct ln_n58_recovery_root_scan *head;
    const struct ln_n58_drain_controller_work *controller;
    const struct ln_n58_drain_reference *reference;
    const uint8_t *wire;
    uint8_t root[4096],projection[4096],logical[1536];
    _Alignas(32) uint8_t raw[4352],verify[4352];
    struct ln_n58_recovery_root desired;
    struct ln_n58_context_policy policy;
    unsigned epoch,section,member,part,offset[3];
    /* Observation only: a program callback is not proof of a NAND pulse. */
    unsigned fault_operation,fault_ce,fault_row,fault_program_result,fault_read_result;
    unsigned fault_pass,fault_difference;
    bool fault_program_called;
    bool repair;
};
bool ln_n58_volume_raw_drain_save_begin(struct ln_n58_recovery_source *,struct ln_n58_wal_mount *,
    const struct ln_n58_recovery_root_scan *,struct ln_n58_drain_save *,
    const struct ln_n58_drain_controller_work *,const struct ln_n58_drain_reference *,const uint8_t *wire);
bool ln_n58_volume_raw_drain_save_poll(struct ln_n58_drain_save *,bool *complete);
#endif
