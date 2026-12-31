#include "status_led.h"

#include <stdbool.h>
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_log.h"

/* R4: LED1 (green) through R10, LED2 (red) through R9. Both cathodes go to GND. */
static const gpio_num_t green_pin = GPIO_NUM_4;
static const gpio_num_t red_pin = GPIO_NUM_10;
static const ledc_channel_t green_channel = LEDC_CHANNEL_0;
static const ledc_channel_t red_channel = LEDC_CHANNEL_1;
static bool ready;
static uint8_t last_red, last_green;

static esp_err_t configure_output(gpio_num_t pin, ledc_channel_t channel)
{
    const ledc_channel_config_t output = {
        .gpio_num = pin,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = channel,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
    };
    return ledc_channel_config(&output);
}

esp_err_t status_led_init(void)
{
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    esp_err_t result = ledc_timer_config(&timer);
    if (result == ESP_OK) result = configure_output(green_pin, green_channel);
    if (result == ESP_OK) result = configure_output(red_pin, red_channel);
    if (result != ESP_OK) return result;
    ready = true;
    ESP_LOGI("STATUS_LED", "QuadREC Mini C3, green GPIO4, red GPIO10, active-high PWM");
    return ESP_OK;
}

/* Only the status loop writes these channels. The combined LEDC API requires
 * the fade service, which this board does not use. */
static esp_err_t update_channel(ledc_channel_t channel, uint8_t duty)
{
    esp_err_t result = ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, duty);
    if (result != ESP_OK) return result;
    return ledc_update_duty(LEDC_LOW_SPEED_MODE, channel);
}

void status_led_set_rgb(uint8_t red, uint8_t green, uint8_t blue)
{
    (void)blue; /* QuadREC Mini C3 has two discrete channels. */
    if (!ready || (red == last_red && green == last_green)) return;
    esp_err_t result = update_channel(red_channel, red);
    if (result == ESP_OK) result = update_channel(green_channel, green);
    if (result != ESP_OK) {
        ledc_stop(LEDC_LOW_SPEED_MODE, red_channel, 0);
        ledc_stop(LEDC_LOW_SPEED_MODE, green_channel, 0);
        ready = false;
        ESP_LOGE("STATUS_LED", "PWM disabled after error %s", esp_err_to_name(result));
        return;
    }
    last_red = red;
    last_green = green;
}
