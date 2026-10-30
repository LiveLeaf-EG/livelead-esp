#include "lcd.h"

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hd44780.h"

hd44780_t* lcd_drv_init(void)
{
    lcd_bus_hd44780_t *bus = lcd_bus_gpio4_create(
        19,
        18,
        17,
        16,
        23,
        22
    );

    if (!bus) {
        return NULL;
    }

    hd44780_t *lcd = lcd_init(bus, HD44780_GEOMETRY_16X2, true);

    if (!lcd) {
        return NULL;
    }

    lcd_clear_screen(lcd);
    lcd_write_str(lcd, "Hello, World~!");
    lcd_set_cursor(lcd, 0, 1);
    lcd_write_str(lcd, "LiveLeaf.");

    return lcd;
}

