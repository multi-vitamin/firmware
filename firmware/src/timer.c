#include <timer.h>
#include <gd32f3x0.h>

static uint32_t timer_global_start;
static uint32_t timer2_start;
static volatile int timer_counter = 0;
static int timer2_counter_start = 0;

void SysTick_Handler_cnt()
{
	if (SysTick->CTRL & (1u << 16)) // Read and Clear COUNTFLAG.
		timer_counter++;
}

static void timer_read_atomic(int *cnt_out, uint32_t *val_out)
{
	int c1, c2;
	uint32_t val;
	do
	{
		c1 = timer_counter;
		val = SysTick->VAL;
		c2 = timer_counter;
	} while (c1 != c2);
	*cnt_out = c1;
	*val_out = val;
}

void timer_global_init()
{
	(void)SysTick->CTRL; // Clear COUNTFLAG.
	timer_counter = 0;
	timer_global_start = (0x1000000U - SysTick->VAL) / 96U;
}

void timer2_init()
{
	int cnt;
	uint32_t val;
	timer_read_atomic(&cnt, &val);
	timer2_start = (0x1000000U - val) / 96U;
	timer2_counter_start = cnt;
}

uint32_t timer_global_get_us()
{
	int cnt;
	uint32_t val;
	timer_read_atomic(&cnt, &val);
	uint32_t us = (0x1000000U - val) / 96U;
	us += (uint32_t)cnt * 0x2AAAAU;
	return us;
}

uint32_t timer2_get_us()
{
	int cnt;
	uint32_t val;
	timer_read_atomic(&cnt, &val);
	uint32_t us = (0x1000000U - val) / 96U;
	us += (uint32_t)(cnt - timer2_counter_start) * 0x2AAAAU;
	return us;
}

uint32_t timer_get_global_total()
{
	return timer_global_get_us() - timer_global_start;
}

uint32_t timer2_get_total()
{
	return timer2_get_us() - timer2_start;
}
