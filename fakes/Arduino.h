// fake Arduino.h, just the basics Mcp23017.h needs
#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#define IRAM_ATTR  // on the esp32 this puts a function in internal ram, on a pc it means nothing
