#include "ad5940_hardware.h"

#if defined(CONFIG_FARADAY_CAGE) || defined(CONFIG_VIRUS_DETECTOR) || defined(CONFIG_PRO_MICRO)

// Our circuit use GPIO0 as interrupt pin.
AGPIOCfg_Type AD5940_EXTERNAL_agpio_cfg = {
    .FuncSet = GP0_INT,
    .InputEnSet = 0,
    .OutputEnSet = AGPIO_Pin0,
    .OutVal = 0,
    .PullEnSet = AGPIO_Pin0,
};

#endif

#if defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL) || defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL_2_LPDAC_TO_LPTIA_RTIA1K) || defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL_2_LPDAC_TO_HSTIA_RTIA1K) || defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL_3)

// Our circuit use GPIO7 as interrupt pin.
AGPIOCfg_Type AD5940_EXTERNAL_agpio_cfg = {
    .FuncSet = GP7_INT,
    .InputEnSet = 0,
    .OutputEnSet = AGPIO_Pin7,
    .OutVal = 0,
    .PullEnSet = AGPIO_Pin7,
};

#endif
