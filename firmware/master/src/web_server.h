#pragma once

#include <Arduino.h>
#include "slave_manager.h"

void webServerInit();

extern IPAddress cfgIp, cfgGw, cfgSub, cfgDns1, cfgDns2;
