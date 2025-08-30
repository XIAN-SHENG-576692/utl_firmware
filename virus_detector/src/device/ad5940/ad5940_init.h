#pragma once

#ifdef __cplusplus
extern "C"
{
#endif

#include "ad5940.h"
#include "ad5940_main.h"
#include "ad5940_utils.h"

AD5940Err ad5940_init(void);

extern AD5940_ClockConfig ad5940_clockConfig;
extern float ad5940_lfoscFrequency;

#ifdef __cplusplus
}
#endif
