/*
 * Copyright (c) 2020 Spacecraft-NX
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms and conditions of the GNU General Public License,
 * version 2, as published by the Free Software Foundation.
 *
 * This program is distributed in the hope it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <gd32f3x0.h>
#include <delay.h>
#include <board.h>
#include <statuscode.h>
#include <leds.h>
#include <fpga.h>
#include <board_id.h>
#include <adc.h>
#include <glitch.h>
#include <clock.h>
#include <sdio.h>
#include <timer.h>
#include <session_info.h>

void systick_irq_config(void)
{
	nvic_priority_group_set(NVIC_PRIGROUP_PRE2_SUB2);
	NVIC_SetPriority(SysTick_IRQn, NVIC_EncodePriority(NVIC_GetPriorityGrouping(), 1U, 0U));
	SysTick->CTRL |= SysTick_CTRL_TICKINT_Msk;
}

void systick_irq_disable(void)
{
	SysTick->CTRL &= ~SysTick_CTRL_TICKINT_Msk;
}

void enter_sleep()
{
	systick_irq_disable();
	leds_off();
	fpga_power_off();
	adc_disable();
	rcu_periph_clock_enable(RCU_PMU);
	while (1)
		pmu_to_standbymode(WFI_CMD);
}

static int is_fatal_training_status(enum STATUSCODE status)
{
	return status != OK_GLITCH_SUCCESS && status != ERR_GLITCH_TOO_MANY_ATTEMPTS;
}

void firmware_main()
{
	delay_init();
	systick_irq_config();
	timer_global_init();
	clocks_init();
	leds_init();
	clock_output_init();
	fpga_init();
	board_id_init();
	uint16_t startup_adc = 0;
	if (adc_init(CONSOLE_STATE_ADC_PORT, CONSOLE_STATE_ADC_PIN, 3) != 0 ||
		adc_wait_eoc_read_checked(&startup_adc) != 0)
	{
		leds_set_pattern(&lp_err_adc);
		delay_ms(5000);
		enter_sleep();
	}
	g_session_info.startup_adc_value = startup_adc;

	int syncAttempt = 100;
	SCB->CCR = SCB->CCR & ~(1 << 3); // no hardfault on UA

	while (1)
	{
		gpio_mode_set(GPIOF, GPIO_MODE_INPUT, GPIO_PUPD_PULLUP, BIT(7));
		delay_ms(5u);
		int pinWhilePulledUp = gpio_input_bit_get(GPIOF, BIT(7));

		// configure GPIO to input with pull-down
		gpio_mode_set(GPIOF, GPIO_MODE_INPUT, GPIO_PUPD_PULLDOWN, BIT(7));
		delay_ms(5u);
		(void)gpio_input_bit_get(GPIOF, BIT(7));

		if (pinWhilePulledUp == 1) // PF7 not held to GND
		{
			break;
		}
		if (syncAttempt == 0)
		{
			enum STATUSCODE rst = config_reset();
			leds_set_pattern(rst == OK_CONFIG_RESET ? &lp_config_reset : &lp_err_firmware);
			while (1) ;
		}
		--syncAttempt;
	}

	if (fpga_reset() != OK_FPGA_RESET)
	{
		leds_set_pattern(&lp_err_fpga);
		delay_ms(5000);
		enter_sleep();
	}

	if (g_session_info.startup_adc_value < 1596)
	{
		enum STATUSCODE status = OK_GLITCH_SUCCESS;
		bool train_failed = false;
		bool train_had_save_error = false;

		config_t cfg;
		if (config_load(&cfg) == ERR_CONFIG_NOT_FILLED)
		{
			int trains_left = 50;
			int train_failures = 0;
			int train_save_ok = 0;
			int train_save_skipped = 0;
			int train_skip_table_full = 0;
			int consecutive_save_fails = 0;
			enum STATUSCODE last_save_err = OK_CONFIG;
			enum STATUSCODE last_skip_reason = OK_CONFIG;
			const int max_train_failures = 3;
			const int max_consecutive_save_fails = 5;
			do
			{
				session_info_t local_si = {0};
				status = glitch(&null_logger, &local_si, true);
				if (status == OK_GLITCH_SUCCESS)
				{
					train_failures = 0;
					if (local_si.config_save_failed)
					{
						enum STATUSCODE save_err = glitch_get_last_config_save_status();
						if (save_err == OK_CONFIG)
							save_err = ERR_FLASH_WRITE_FAIL;
						last_save_err = save_err;
						train_had_save_error = true;
						consecutive_save_fails++;
						// Keep lp_err_firmware override from glitch_attempt(); do NOT replace with green
						if (consecutive_save_fails >= max_consecutive_save_fails)
						{
							status = last_save_err;
							train_failed = true;
							leds_set_pattern(&lp_err_firmware);
							break;
						}
					}
					else if (local_si.config_save_skipped)
					{
						enum STATUSCODE skip_reason = glitch_get_last_config_save_status();
						last_skip_reason = skip_reason;
						if (skip_reason == ERR_CONFIG_TABLE_FULL)
							train_skip_table_full++;
						// Save was skipped (do not count as saved or blink green)
						trains_left--;
						train_save_skipped++;
						consecutive_save_fails = 0;
					}
					else
					{
						trains_left--;
						train_save_ok++;
						consecutive_save_fails = 0;
						leds_override(100, &lp_glitch_done); // green blink only when config_save() actually succeeded
					}
				}
				else
				{
					train_failures++;
					if (is_fatal_training_status(status) || train_failures >= max_train_failures)
					{
						train_failed = true;
						break;
					}
				}
			} while (trains_left > 0);

			if (!train_failed && train_save_ok == 0)
			{
				if (train_save_skipped > 0)
				{
					if (train_skip_table_full == train_save_skipped)
						status = ERR_CONFIG_TABLE_FULL;
					else if (last_skip_reason != OK_CONFIG)
						status = last_skip_reason;
					else
						status = ERR_CONFIG_NOT_FILLED;
				}
				else
				{
					status = (last_save_err != OK_CONFIG) ? last_save_err : ERR_FLASH_WRITE_FAIL;
				}
				train_failed = true;
				leds_set_pattern(&lp_err_firmware);
			}
		}

		if (train_had_save_error)
			g_session_info.train_save_had_error = 1;

		if (!train_failed)
			status = glitch(&null_logger, &g_session_info, false);
		systick_irq_disable();

		if (status == OK_GLITCH_SUCCESS)
		{
			enum STATUSCODE sdio_status = sdio_handler();
			if (sdio_status != OK)
			{
				status = sdio_status;
				leds_set_pattern(&lp_err_fpga);
			}
		}

		fpga_power_off(); // so cannot interfere with eMMC
		if (status == OK_GLITCH_SUCCESS)
		{
			leds_set_pattern_delayed(&lp_off, 2000);
			delay_ms(2000);
		}
		else
			delay_ms(5000); // slightly longer LED visible for error
	}
	enter_sleep();
}
