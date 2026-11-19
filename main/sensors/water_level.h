#ifndef WATER_LEVEL_H
#define WATER_LEVEL_H

#include "esp_err.h"

esp_err_t waterlevel_init(void);
bool waterlevel_read();

#endif