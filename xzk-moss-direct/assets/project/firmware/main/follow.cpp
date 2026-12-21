#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32C3
#include "follow_core.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {
constexpr gpio_num_t left = GPIO_NUM_4, right = GPIO_NUM_3;
constexpr gpio_num_t pan = GPIO_NUM_5, tilt = GPIO_NUM_6;
constexpr ledc_mode_t speed = LEDC_LOW_SPEED_MODE;

void servo(ledc_channel_t channel, gpio_num_t pin) {
    ledc_channel_config_t c{};
    c.gpio_num = pin;
    c.speed_mode = speed;
    c.channel = channel;
    c.timer_sel = LEDC_TIMER_0;
    c.duty = 0;
    ESP_ERROR_CHECK(ledc_channel_config(&c));
}

void set_angle(ledc_channel_t channel, int angle) {
    ESP_ERROR_CHECK(ledc_set_duty(speed, channel, follow::duty(angle)));
    ESP_ERROR_CHECK(ledc_update_duty(speed, channel));
}

void track(void *) {
    follow::Head head;
    const TickType_t start = xTaskGetTickCount();
    for (;;) {
        uint32_t now = (xTaskGetTickCount() - start) * portTICK_PERIOD_MS;
        if (head.tick(now, !gpio_get_level(left), !gpio_get_level(right), esp_random())) {
            set_angle(LEDC_CHANNEL_0, head.horizontal());
            set_angle(LEDC_CHANNEL_1, head.vertical());
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
}

extern "C" void follow_quiet(void) {
    // No pull-up or centering pulse during USB installation / provisioning.
    for (auto pin : {pan, tilt}) {
        ESP_ERROR_CHECK(gpio_set_level(pin, 0));
        ESP_ERROR_CHECK(gpio_pullup_dis(pin));
        ESP_ERROR_CHECK(gpio_pulldown_en(pin));
        ESP_ERROR_CHECK(gpio_set_direction(pin, GPIO_MODE_OUTPUT));
    }
}

extern "C" void follow_start(void) {
    gpio_config_t inputs{};
    inputs.mode = GPIO_MODE_INPUT;
    inputs.pin_bit_mask = (1ULL << left) | (1ULL << right);
    inputs.pull_up_en = GPIO_PULLUP_ENABLE;
    ESP_ERROR_CHECK(gpio_config(&inputs));
    ledc_timer_config_t timer{};
    timer.speed_mode = speed;
    timer.timer_num = LEDC_TIMER_0;
    timer.duty_resolution = LEDC_TIMER_14_BIT;
    timer.freq_hz = 50;
    timer.clk_cfg = LEDC_AUTO_CLK;
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    servo(LEDC_CHANNEL_0, pan);
    servo(LEDC_CHANNEL_1, tilt);
    ESP_ERROR_CHECK(xTaskCreate(track, "follow", 4096, nullptr, 2, nullptr) == pdPASS
                    ? ESP_OK : ESP_ERR_NO_MEM);
}
#endif
