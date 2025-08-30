#pragma once

#ifdef __cplusplus
extern "C"
{
#endif

#include <zephyr/device.h>

int uart0_init(
    struct device *const uart_dev,
    void (*const serial_cb) (const struct device *dev, void *user_data)
);

#ifdef __cplusplus
}
#endif
