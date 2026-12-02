#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>

#define LED2_NODE DT_ALIAS(led2)
#define LED0_NODE DT_ALIAS(led0)
#define BUTTON_NODE DT_ALIAS(sw0)


// Configuração do botão
static const struct gpio_dt_spec button = GPIO_DT_SPEC_GET(BUTTON_NODE, gpios);
static struct gpio_callback button_cb_data;
static int64_t last_button_time;


// LED interno 
static const struct gpio_dt_spec ledVermelho = GPIO_DT_SPEC_GET(LED2_NODE, gpios);
static const struct gpio_dt_spec ledVerde    = GPIO_DT_SPEC_GET(LED0_NODE, gpios);
static const struct gpio_dt_spec sinal       = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), sinal_gpios);

void button_isr(const struct device *dev,
                struct gpio_callback *cb,
                uint32_t pins)
{
    int64_t now = k_uptime_get();

    if ((pins & BIT(button.pin)) && (now - last_button_time >= 200)) {
        last_button_time = now;
    }
}

void main(void)
{
    gpio_pin_configure_dt(&ledVermelho,     GPIO_OUTPUT_INACTIVE);
    gpio_pin_configure_dt(&ledVerde,        GPIO_OUTPUT_INACTIVE);
    gpio_pin_configure_dt(&sinal,           GPIO_OUTPUT_INACTIVE);

    gpio_pin_configure_dt(&button, GPIO_INPUT);
	gpio_init_callback(&button_cb_data, button_isr, BIT(button.pin));
	gpio_add_callback(button.port, &button_cb_data);
	gpio_pin_interrupt_configure_dt(&button, GPIO_INT_EDGE_TO_ACTIVE);
}
