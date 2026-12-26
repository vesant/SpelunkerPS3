/* persistent config.ini reader and writer with usb fallback and discovered ip cache */
#ifndef SPELUNKR_CONFIG_H
#define SPELUNKR_CONFIG_H

#include "state.h"

void config_set_defaults(app_config_t *cfg);
int config_load(app_config_t *cfg);
int config_save(const app_config_t *cfg);

#endif
