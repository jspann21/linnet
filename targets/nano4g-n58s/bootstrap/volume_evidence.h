#ifndef LINNET_N58_VOLUME_EVIDENCE_H
#define LINNET_N58_VOLUME_EVIDENCE_H
#include <stdbool.h>
#include <stdint.h>
/* Foreground, exclusively frozen read-only mapper snapshot. No NAND/USB I/O.
 * Requires the exact current mapper epoch, complete reconciled ownership,
 * complete factory searches, admitted whole VFL groups and the complete raw-FF
 * audit of every reconciled free block. Expected epoch is NOT a Root RAM epoch.
 * The native owner must keep every mutator frozen before and after this call.
 * LNN4ADM1 is1024 canonical bytes: discovered geometry/control identities,
 * full legacy-context SHA, mapper ownership SHA, free-audit SHA, four complete
 * VFL-record hashes (data+protected metadata+source row), four complete factory
 * page hashes, source rows and at most20 virtual/physical free-block tuples.
 * Four-CE Root placement, exact Apple/bootstrap outside-VFL recovery backups,
 * descriptor/region authentication, R pins/readback, INIT/DRAIN and raw writer
 * admission remain separate. This record NEVER grants program/erase authority.
 * No fallback to diagnostics or source addresses supplied by USB. No unit IDs
 * or captured addresses are compiled in. Reject leaves output unchanged.
 * Unavailable unless both FTL and complete free/factory audits are compiled. */
bool ln_n58_volume_evidence(uint32_t mapper_epoch,uint8_t out[1024]);
#ifdef LINNET_N58_DEVICE_VFL
struct ln_n58_recovery_pins;
bool ln_n58_volume_vfl_pins(uint32_t mapper_epoch,const struct ln_n58_recovery_pins *pins);
#endif
#endif
