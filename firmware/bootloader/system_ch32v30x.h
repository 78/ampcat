#ifndef __SYSTEM_CH32V30x_H
#define __SYSTEM_CH32V30x_H

#include <stdint.h>

extern uint32_t SystemCoreClock;
extern uint8_t  g_clock_from_hse;

void SystemInit(void);

#endif
