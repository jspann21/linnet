#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "linnet_target.h"

static inline bool ln_battery_capacity_valid(uint32_t mah){
    return mah>=50u&&mah<=10000u&&mah%LINNET_BATTERY_CAPACITY_STEP_MAH==0;
}
static inline uint32_t ln_battery_capacity_next(uint32_t mah,int32_t direction){
    if(direction<0&&mah>50u)return mah-LINNET_BATTERY_CAPACITY_STEP_MAH;
    if(direction>0&&mah<10000u)return mah+LINNET_BATTERY_CAPACITY_STEP_MAH;
    return mah;
}
