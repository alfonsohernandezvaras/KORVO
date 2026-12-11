#pragma once
#include <stdbool.h>
bool ia13_busy(void);
void ia13_init(void);
void ia13_notify(void);

/* EXP04: estado 0=idle, 1=procesando, 2=finalizado, 3=error; porcentaje bits 0..7. */
unsigned ia13_progress(void);
