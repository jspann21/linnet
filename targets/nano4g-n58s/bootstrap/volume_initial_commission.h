#ifndef LINNET_N58_VOLUME_INITIAL_COMMISSION_H
#define LINNET_N58_VOLUME_INITIAL_COMMISSION_H
#include "volume_initial_relocation.h"
/* Native fixed-operation lifetime. Its caller must first freeze/drain the
 * normal storage service and retain the completed native reader, its exact
 * disjoint inputs, file inventory and result. No host plan importer exists.
 * Every address and frame derives from that uninterrupted native preparation.
 * This interface is separate from Root publication and never touches CE0 or
 * the historical live source block. Only the isolated preparation role queues
 * this fixed operation; it has no Root-publication or cold replay entry. */
bool ln_n58_volume_initial_commission_begin(struct ln_n58_relocation_work *,
    const struct ln_n58_relocation_files *,const struct ln_n58_relocation_result *,
    uint64_t partition,uint64_t sectors);
void ln_n58_volume_initial_commission_poll(void);
void ln_n58_volume_initial_commission_status(uint32_t words[14]);
bool ln_n58_volume_initial_commission_return_ready(void);
#endif
