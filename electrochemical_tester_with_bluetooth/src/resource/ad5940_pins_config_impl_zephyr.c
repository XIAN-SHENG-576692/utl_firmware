#include "ad5940_pins_config_impl_zephyr.h"

#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include "driver_gpio_impl_zephyr.h"

#include "spi.h"

const struct spi_config spi_1_cfg = {
	.operation = 
		SPI_OP_MODE_MASTER
		| SPI_WORD_SET(8)
		| SPI_TRANSFER_MSB,
	.frequency = 6400000,
	.slave = SPI_OP_MODE_MASTER,
};
struct k_poll_signal spi_1_done_sig = K_POLL_SIGNAL_INITIALIZER(spi_1_done_sig);

const struct device *const spi_1_device = DEVICE_DT_GET(
	DT_NODELABEL(spi1)
);

const struct gpio_dt_spec spi_1_cs = GPIO_DT_SPEC_GET(
	ZEPHYR_USER_PATH, 
	ad5940_cs_gpios
);

#if defined(CONFIG_FARADAY_CAGE) || defined(CONFIG_VIRUS_DETECTOR) || defined(CONFIG_PRO_MICRO)

gpio_debounce_ctx_t ad5940_gpio0_ctx;
const struct gpio_dt_spec ad5940_gpio0_dt = GPIO_DT_SPEC_GET(
    ZEPHYR_USER_PATH,
    ad5940_gpio0_gpios
);

const struct gpio_dt_spec ad5940_reset_dt = GPIO_DT_SPEC_GET(
	ZEPHYR_USER_PATH,
	ad5940_reset_gpios
);

#endif

#if defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL) || defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL_2_LPDAC_TO_LPTIA_RTIA1K) || defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL_2_LPDAC_TO_HSTIA_RTIA1K) || defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL_3)

gpio_debounce_ctx_t ad5940_gpio7_ctx;
const struct gpio_dt_spec ad5940_gpio7_dt = GPIO_DT_SPEC_GET(
    ZEPHYR_USER_PATH,
    ad5940_gpio7_gpios
);

#endif
