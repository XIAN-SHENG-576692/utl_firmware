#include <stdio.h>
#include <stdatomic.h>
#include <soc.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/types.h>

#include <zephyr/logging/log.h>
#define LOG_MODULE_NAME main
static LOG_MODULE_REGISTER(LOG_MODULE_NAME);

#include "kernel_sleep.h"

#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include "spi.h"

#define ZEPHYR_USER_PATH DT_PATH(zephyr_user)

static const struct spi_config spi_1_cfg = {
	.operation = 
		SPI_OP_MODE_MASTER
		| SPI_WORD_SET(8)
		| SPI_TRANSFER_MSB,
	.frequency = 6400000,
	.slave = SPI_OP_MODE_MASTER,
};
static struct k_poll_signal spi_1_done_sig = K_POLL_SIGNAL_INITIALIZER(spi_1_done_sig);

static const struct device *const spi_1_device = DEVICE_DT_GET(
	DT_NODELABEL(spi1)
);

static const struct gpio_dt_spec spi_1_cs = GPIO_DT_SPEC_GET(
	ZEPHYR_USER_PATH, 
	spi_cs_gpios
);

int main(void)
{
    int err = 0;

	err = z_impl_spi_device_init(spi_1_device);
	if(err)
	{
		return err;
	}

	err = z_impl_spi_cs_init(&spi_1_cs);
	if(err)
	{
		return err;
	}

	#define SPI_BUFF_LEN 5
	uint8_t pSendBuffer[SPI_BUFF_LEN];
	uint8_t pRecvBuff[SPI_BUFF_LEN];
	uint8_t counter = 0;
	for(;;)
	{
		for(size_t i = 0; i < SPI_BUFF_LEN; i++)
		{
			pSendBuffer[i] = counter++;
		}
    	z_impl_spi_cs_select(&spi_1_cs, false);
		z_impl_spi_transfer(
			spi_1_device,
			&spi_1_cfg,
			&spi_1_done_sig,
			pSendBuffer,
			pRecvBuff,
			SPI_BUFF_LEN
		);
    	z_impl_spi_cs_select(&spi_1_cs, true);
	}

	return 0;
}
