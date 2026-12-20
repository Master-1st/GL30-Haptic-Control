#ifndef GL30_STOP_TEST_DRIVER_GPIO_H
#define GL30_STOP_TEST_DRIVER_GPIO_H
#include "../fake_idf.h"

typedef int gpio_num_t;
enum { GPIO_NUM_1=1, GPIO_MODE_INPUT=1, GPIO_PULLUP_ENABLE=1,
       GPIO_PULLDOWN_DISABLE=0, GPIO_INTR_DISABLE=0 };
typedef struct {
    uint64_t pin_bit_mask;
    int mode, pull_up_en, pull_down_en, intr_type;
} gpio_config_t;

static int fake_gpio_1_level=1;

static inline int gpio_get_level(gpio_num_t pin)
{
    return pin==GPIO_NUM_1?fake_gpio_1_level:1;
}

static inline esp_err_t gpio_config(const gpio_config_t *config)
{
    (void)config;
    return ESP_OK;
}
#endif
