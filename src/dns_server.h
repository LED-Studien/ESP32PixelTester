#pragma once

// Minimaler DNS-Server für das Captive Portal: beantwortet jede A-Anfrage
// mit der IP-Adresse des Access Points. Dadurch landen Handys/Laptops, die
// mit dem AP verbunden sind, automatisch auf der Konfigurationsseite.

#include "esp_err.h"

esp_err_t dns_server_start(void);
