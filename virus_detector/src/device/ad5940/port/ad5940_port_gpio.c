#include "ad5940_port_gpio.h"

#include "driver_gpio_impl_zephyr.h"

gpio_debounce_ctx_t ad5940_gpio0_ctx;
const struct gpio_dt_spec ad5940_gpio0_dt = GPIO_DT_SPEC_GET(
    ZEPHYR_USER_PATH,
    ad5940_gpio0_gpios
);

const struct gpio_dt_spec ad5940_reset_dt = GPIO_DT_SPEC_GET(
	ZEPHYR_USER_PATH,
	ad5940_reset_gpios
);
