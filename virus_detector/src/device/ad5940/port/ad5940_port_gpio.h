#pragma once

#ifdef __cplusplus
extern "C"
{
#endif

#include "gpio_debounce.h"

extern gpio_debounce_ctx_t ad5940_gpio0_ctx;
extern const struct gpio_dt_spec ad5940_gpio0_dt;

extern const struct gpio_dt_spec ad5940_reset_dt;

#ifdef __cplusplus
}
#endif
