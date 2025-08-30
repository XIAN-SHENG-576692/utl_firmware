#include "ad5940_port_intc0_impl_zephyr.h"

#include "gpio_debounce.h"

#include "ad5940_lock.h"
#include "ad5940_port_gpio.h"

#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(ad5940_intc0, LOG_LEVEL_INF);

#include "uart.h"

static void ad5940_intc0_triggered(void)
{
    ad5940_afeintc0_lock_boardcast();
    printk("INTC0 triggered\n");
}

int AD5940_intc0_impl_zephyr_init(void)
{
    int ret;

    ret = z_impl_gpio_debounce_init(
        &ad5940_gpio0_ctx,
        &ad5940_gpio0_dt,
        GPIO_INPUT,
        // K_MSEC(20),
        K_USEC(100),
        NULL,
        ad5940_intc0_triggered
    );
    if (ret) {
        LOG_ERR("GPIO device not ready");
        return -ENODEV;
    }

    return ret;
}
