#ifndef LINNET_N58_BOOT_CHANGE_INTERNAL_H
#define LINNET_N58_BOOT_CHANGE_INTERNAL_H
#include "boot_journal.h"
/* Internal common CPU operation, NOT another state wire format or admission.
 * Version-specific wrappers must validate their full canonical source, exact
 * expected-head SHA, immutable fields, disjoint buffers and source phase first.
 * apply validates complete LNOS/slot identity and calls the shared Boot API.
 * It changes only Boot/slot fields in already-decoded Base; no root generation,
 * previous digest, semantic identity, map or recovery fields are published here.
 * REFUSED may change scratch Base; callers never encode it on that result.
 * PREPARED is not a durable attempt/healthy ACK or execution authority. */
bool ln_n58_boot_request_valid(const struct ln_n58_boot_change *request,
    const uint8_t *image,unsigned bytes);
enum ln_n58_boot_change_result ln_n58_boot_change_apply(struct ln_n58_journal_root *base,
    const struct ln_n58_boot_change *request,const uint8_t *image,unsigned bytes);
enum ln_n58_boot_change_result ln_n58_boot_change_apply_progress(struct ln_n58_journal_root *base,
    const struct ln_n58_boot_change *request,const uint8_t *image,unsigned bytes,
    void (*progress)(void *context),void *context);
#endif
