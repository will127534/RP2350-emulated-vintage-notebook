#pragma once
#include <stdint.h>
/* one control frame from the RP2350 link (main.cpp) */
struct Ctl { uint8_t n, d[255]; };
