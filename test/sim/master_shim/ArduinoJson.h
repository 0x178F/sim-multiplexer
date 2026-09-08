#pragma once
/* The real ArduinoJson. Telling it Arduino Strings exist makes it use its own
   ::String reader and writer, so the JSON the firmware produces here is the
   same JSON it produces on the board -- not a second implementation written to
   agree with it. */
#include "Arduino.h"
#define ARDUINOJSON_ENABLE_ARDUINO_STRING 1
#define ARDUINOJSON_ENABLE_STD_STRING     1
#include <ArduinoJson.hpp>
using namespace ArduinoJson;
