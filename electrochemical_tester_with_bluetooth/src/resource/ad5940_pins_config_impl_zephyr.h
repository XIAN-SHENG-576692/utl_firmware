#pragma once

#ifdef __cplusplus
extern "C"
{
#endif

#include "gpio_debounce.h"

#include "driver_gpio_impl_zephyr.h"
#include "spi.h"

extern const struct spi_config spi_1_cfg;
extern struct k_poll_signal spi_1_done_sig;
extern const struct device *const spi_1_device;
extern const struct gpio_dt_spec spi_1_cs;

#if defined(CONFIG_FARADAY_CAGE) || defined(CONFIG_VIRUS_DETECTOR) || defined(CONFIG_PRO_MICRO)

extern gpio_debounce_ctx_t ad5940_gpio0_ctx;
extern const struct gpio_dt_spec ad5940_gpio0_dt;

extern const struct gpio_dt_spec ad5940_reset_dt;

#endif

#if defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL) || defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL_2_LPDAC_TO_LPTIA_RTIA1K) || defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL_2_LPDAC_TO_HSTIA_RTIA1K) || defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL_3)

extern gpio_debounce_ctx_t ad5940_gpio7_ctx;
extern const struct gpio_dt_spec ad5940_gpio7_dt;

#endif

#ifdef __cplusplus
}
#endif
