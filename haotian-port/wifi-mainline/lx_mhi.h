#ifndef LX_MHI_H
#define LX_MHI_H

/* The PEACH transport through the standard Linux MHI host (wifi/lx/src/lx_mhi.c). */
int lx_mhi_power_up(void *bar, unsigned long bar_len, unsigned device_id);
void lx_mhi_power_down(void);

#endif
