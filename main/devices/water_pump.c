#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led.h"
#include <stdio.h>

#define RELAY_GPIO_PIN GPIO_NUM_26

// للـ Active Low:
#define RELAY_OFF 1
#define RELAY_ON  0

#define RELAY_GPIO_PIN GPIO_NUM_26

void relay_init(void) {
    gpio_config_t io_conf = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT_OD,         // نمط Open Drain يعزل فرق جهد الـ 5V
        .pin_bit_mask = (1ULL << RELAY_GPIO_PIN),
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en = GPIO_PULLUP_DISABLE     // لا تفعل الـ pull-up لترك الخط عائماً عند 1
    };
    gpio_config(&io_conf);

    // إيقاف الريلاي (ترك البن عائماً Hi-Z ليقرأ الموديول 5V ويفصل)
    gpio_set_level(RELAY_GPIO_PIN, 1);
}

void start_watering(void) {
    led_red_toggle();

    // تشغيل: سحب البن للأرضي بقوة
    gpio_set_level(RELAY_GPIO_PIN, 0);
    printf("RELAY ON!\n");

    vTaskDelay(pdMS_TO_TICKS(3000));  // 3 ثواني كافية جداً لري النبات وتمنع ارتفاع حرارة الموتور

    // إيقاف: ترك البن عائماً
    gpio_set_level(RELAY_GPIO_PIN, 1);
    printf("RELAY OFF!\n");

    led_red_toggle();
}