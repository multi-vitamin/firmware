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
#include <bootloader.h>
#include <delay.h>
#include <leds.h>
#include <fpga.h>
#include <board_id.h>
#include <device.h>
#include <adc.h>
#include <glitch.h>
#include <clock.h>
#include <payload.h>
#include <timer.h>
#include <sdio.h>
#include <statuscode.h>
#include <string.h>
#include <sprintf.h>
#include <stdarg.h>

struct bootloader_usb *g_usb;

void dbglog(char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);

	if (g_usb)
	{
		char tmp[128];
		int len = vsnprintf(tmp, sizeof(tmp), fmt, ap);
		if (len >= (int)sizeof(tmp))
			len = (int)sizeof(tmp) - 1;
		int off = 0;
		while (off < len)
		{
			int chunk = len - off;
			if (chunk > 63)
				chunk = 63;
			memcpy(g_usb->send_buffer, tmp + off, (size_t)chunk);
			g_usb->send_data(chunk);
			off += chunk;
		}
	}

	va_end(ap);
}

void dbg_logger_start()
{
	dbglog("# Diagnose report:\n");
}

void dbg_logger_device_type(enum DEVICE_TYPE dt)
{
	if (dt == DEVICE_TYPE_ERISTA)
		dbglog("Device type: Erista (V1)\n");
	else if (dt == DEVICE_TYPE_MARIKO)
		dbglog("Device type: Mariko (V2)\n");
	else if (dt == DEVICE_TYPE_LITE)
		dbglog("Device type: Lite\n");
	else
		dbglog("Device type: unknown\n");
}

void dbg_logger_glitching_started()
{
	dbglog("Glitching started\n");
}

void dbg_logger_payload_flash_res_and_cid(uint32_t status, uint8_t *cid)
{
	if (status == 0x900D0008)
	{
		dbglog("# CID: ");
		for (int i = 0; i < 16; ++i)
		{
			dbglog("%02X", cid[i]);
		}
		dbglog(" ");
		switch (cid[0])
		{
			case 0x15:
				dbglog("Samsung");
				if (!memcmp(&cid[3], "BJTD4R", 6))
					dbglog(" KLMBG2JETD-B041 32GB");
				else if (!memcmp(&cid[3], "BJNB4R", 6))
					dbglog(" KLMBG2JENB-B041 32GB");
				break;
			case 0x11:
				dbglog("Toshiba");
				if (!memcmp(&cid[3], "032G32", 6))
					dbglog(" THGBMHG8C2LBAIL 32GB");
				break;
			case 0x90:
				dbglog("Hynix");
				if (!memcmp(&cid[3], "hB8aP>", 6))
					dbglog(" H26M62002JPR 32GB");
				break;
		}
		dbglog("\n");
	}
	dbglog("# Status: %X\n", status);
}

void dbg_logger_new_config_and_save(glitch_cfg_t *new_cfg, int save_ret)
{
	dbglog("new cfg: [%d, %d.%d] save res: %x\n", new_cfg->offset, new_cfg->width, new_cfg->subcycle_delay, save_ret);
}

void dbg_logger_glitch_result(glitch_cfg_t *new_cfg, uint8_t glitch_res, uint8_t mmc_flags, unsigned int datalen, uint8_t *data, uint8_t glitch_flags)
{
	dbglog("glitch info: [%d, %d, %d] {%d} %x %x ", new_cfg->offset, new_cfg->width, new_cfg->subcycle_delay, glitch_res, mmc_flags, glitch_flags);
	for (unsigned int i = 0; i < datalen; ++i)
	{
		dbglog("%02X", data[i]);
	}
	dbglog("\n");
}

void dbg_logger_end()
{
	dbglog("Done.\n");
}

void dbg_logger_adc(uint32_t value)
{
	dbglog("adc: %d (flag %x)\n", value & 0xFFFF, value >> 16);
}

void dbg_logger_stats(uint32_t attempt, uint16_t offset, uint8_t width, uint8_t subcycle, uint8_t needs_reflash)
{
	dbglog("Attempt: %d, offset: %d, width: %d, subcycle: %d, needs_reflash: %d\n", attempt, offset, width, subcycle, needs_reflash);
}

logger dbg_logger =
{
	dbg_logger_start,
	dbg_logger_device_type,
	dbg_logger_glitching_started,
	dbg_logger_payload_flash_res_and_cid,
	dbg_logger_new_config_and_save,
	dbg_logger_glitch_result,
	dbg_logger_end,
	dbg_logger_adc,
	dbg_logger_stats
};

int wait_for_power_on(enum DEVICE_TYPE *pdt)
{
	enum DEVICE_TYPE device = detect_device_type();
	*pdt = device;
	if (fpga_has_comm_error())
		return ERR_FPGA_STATUS_FAIL;
	if (device == DEVICE_TYPE_UNKNOWN && adc_get_last_error() != 0)
		return adc_get_last_error();

	struct adc_param ap;

	int ret = init_device_specific_adc(device, &ap);
	if (ret)
		return ret;

	ret = adc_wait_for_min_value(&dbg_logger, ap.poweron_threshold, 0);
	if (ret)
		return ret;

	return OK_FPGA_RESET;
}

int reset_device_and_wait_for_power_on()
{
	enum DEVICE_TYPE device = detect_device_type();
	if (fpga_has_comm_error())
		return ERR_FPGA_STATUS_FAIL;
	if (device == DEVICE_TYPE_UNKNOWN && adc_get_last_error() != 0)
		return adc_get_last_error();
	fpga_reset_device(0);

	struct adc_param ap;
	int ret = init_device_specific_adc(device, &ap);
	if (ret)
		return ret;

	ret = adc_wait_for_min_value(&dbg_logger, ap.poweron_threshold, 0);
	if (ret)
		return ret;

	return OK_FPGA_RESET;
}

void debug_led_blink_success()
{
	// Green for 2s, then back to USB indicator
	led_pattern_t green = {solid, 0x00, 0xFF, 0x00};
	leds_set_pattern(&green);
	leds_set_pattern_delayed(&lp_usb, 2000);
}

void debug_main(struct bootloader_usb *usb)
{
	g_usb = usb;

	SCB->CCR = SCB->CCR & ~(1 << 3); // no hardfault on UA
	delay_init();
	systick_irq_config();
	clocks_init();
	timer_global_init();
	leds_set_pattern(&lp_usb);
	leds_init();
	clock_output_init();
	fpga_init();
	board_id_init();

	uint8_t first = 1;
	while (1)
	{
		int received_len;
		if (!first)
		{
			do
			{
				g_usb->wait_till_ready();
				received_len = g_usb->receive_data();
			}
			while (!received_len);
		}
		else
		{
			received_len = 1;
			first = 0;
		}
		dbglog("> %c\n", g_usb->receive_buffer[0]);

		switch (g_usb->receive_buffer[0])
		{
			case 'v':
			{
				enum BOARD_ID bid = board_id_get();
				if (bid == BOARD_ID_CORE)
					dbglog("# Board ID: SX Core, ");
				else if (bid == BOARD_ID_LITE)
					dbglog("# Board ID: SX Lite, ");
				else
					dbglog("# Board ID: Unknown, ");

				fpga_reset();
				uint32_t fpga_type = fpga_read_type();
				char fpgaid[5];
				memcpy(fpgaid, &fpga_type, 4);
				fpgaid[4] = '\0';
				dbglog(" FPGA ID: %s\n", fpgaid);
				break;
			}
			case 'p':
			{
				dbglog("# Programming eMMC payload...\n");
				enum STATUSCODE status = fpga_reset();
				uint8_t cid[16] = {0};
				if (status == OK_FPGA_RESET)
				{
					enum DEVICE_TYPE dt;
					status = wait_for_power_on(&dt);
					if (status == OK_FPGA_RESET)
					{
						status = flash_payload(cid, dt);
						if (status == OK_FLASH_SUCCESS)
							debug_led_blink_success();
					}
					else
						leds_set_pattern(&lp_err_adc);
				}
				else
					leds_set_pattern(&lp_err_fpga);

				dbg_logger_payload_flash_res_and_cid(status, cid);
				if (status == ERR_UNKNOWN_DEVICE)
					dbglog("# Please make sure console is powered on\n");
				break;
			}
			case 'd':
			{
				dbglog("# Diagnosing...\n");

				glitch_reset_session_state();
				enum STATUSCODE status = fpga_reset();
				session_info_t si = {0};
				if (status == OK_FPGA_RESET)
					status = glitch(&dbg_logger, &si, false);

				dbglog("# Diagnose status: %08X\n", status);
				if (status == ERR_UNKNOWN_DEVICE)
					dbglog("# Please make sure console is powered on\n");
				else if (status == OK_GLITCH_SUCCESS)
				{
					if (si.config_save_failed)
					{
						dbglog("# Glitch succeeded, config save FAILED (%08X)!\n", glitch_get_last_config_save_status());
						leds_set_pattern(&lp_err_firmware);
						leds_set_pattern_delayed(&lp_usb, 2000);
					}
					else if (si.config_save_skipped)
					{
						enum STATUSCODE skip_reason = glitch_get_last_config_save_status();
						if (skip_reason == ERR_CONFIG_TABLE_FULL)
							dbglog("# Glitch succeeded (table full, save skipped)\n");
						else if (skip_reason != OK_CONFIG)
							dbglog("# Glitch succeeded (save skipped: %08X)\n", skip_reason);
						else
							dbglog("# Glitch succeeded (save skipped)\n");
						leds_set_pattern_delayed(&lp_usb, 2000);
					}
					else
					{
						debug_led_blink_success();
						dbglog("# Success!\n");
					}
#if 0
					fpga_enter_cmd_mode();
					dbglog("# Wait for command...\n");

					uint8_t recv_buffer[512];
					uint8_t resp_buffer[512];
					do
					{
						fpga_pre_recv();
						fpga_select_active_buffer(1);
						fpga_read_buffer(recv_buffer, sizeof(recv_buffer));
						fpga_post_recv();
						dbglog("# Got command: %x %x %x\n", recv_buffer[0], recv_buffer[1], recv_buffer[2]);
						if (recv_buffer[0] != 0xAA)
						{
							resp_buffer[0] = ~recv_buffer[0];
							*(uint32_t *) &resp_buffer[1] = 0x70000000;
							fpga_select_active_buffer(1);
							fpga_write_buffer(resp_buffer, sizeof(resp_buffer));
							fpga_post_send();
						}
					}
					while (recv_buffer[0] != 0xBB);
#endif
				}
				break;
			}

			case 's':
			{
				dbglog("# Diagnosing into SDIO handler...\n");

				glitch_reset_session_state();
				enum STATUSCODE status = fpga_reset();
				session_info_t si = {0};
				if (status == OK_FPGA_RESET)
					status = glitch(&dbg_logger, &si, false);

				dbglog("# Diagnose status: %08X\n", status);
				if (status == ERR_UNKNOWN_DEVICE)
					dbglog("# Please make sure console is powered on\n");
				else if (status == OK_GLITCH_SUCCESS)
				{
					if (si.config_save_failed)
						dbglog("# Warning: glitch succeeded, config save FAILED (%08X)!\n", glitch_get_last_config_save_status());
					else if (si.config_save_skipped)
					{
						enum STATUSCODE skip_reason = glitch_get_last_config_save_status();
						if (skip_reason == ERR_CONFIG_TABLE_FULL)
							dbglog("# Notice: glitch succeeded (table full, skipped)\n");
						else if (skip_reason != OK_CONFIG)
							dbglog("# Notice: glitch succeeded (save skipped: %08X)\n", skip_reason);
						else
							dbglog("# Notice: glitch succeeded (save skipped)\n");
					}
					else
						debug_led_blink_success();
					dbglog("# Running SDIO handler!\n");
					enum STATUSCODE sdio_status = sdio_handler();
					if (sdio_status == OK)
					{
						dbglog("Deep sleep received, SDIO handler done\n");
						leds_set_pattern(&lp_usb);
					}
					else
					{
						dbglog("# SDIO handler error: %08X\n", sdio_status);
						leds_set_pattern(&lp_err_fpga);
					}
				}
				break;
			}

			case 'b':
			{
				dbglog("# Boot\n");
				enum STATUSCODE status = fpga_reset();
				if (status == OK_FPGA_RESET)
					status = reset_device_and_wait_for_power_on();
				dbglog("# Status: %08X\n", status);
				if (status == OK_FPGA_RESET)
				{
					debug_led_blink_success();
					dbglog("# Success!\n");
				}
				else
					leds_set_pattern(&lp_err_adc);
				break;
			}
			case 'r':
			{
				dbglog("# Resetting to factory settings...\n");
				enum STATUSCODE rst = config_reset();
				dbglog("# Status: %08X\n", rst);
				leds_set_pattern(rst == OK_CONFIG_RESET ? &lp_config_reset : &lp_err_firmware);
				leds_set_pattern_delayed(&lp_usb, 2000);
				break;
			}
			case 't':
			{
				dbglog("# Training...\n");
				glitch_reset_session_state();
				uint32_t status = fpga_reset();
				if (status == OK_FPGA_RESET)
				{
					const int target_steps = 50;
					int trains_left = target_steps;
					int steps_done = 0;
					int save_ok = 0;
					int save_skipped = 0;
					int skip_table_full = 0;
					int save_fail = 0;
					int consecutive_save_fails = 0;
					enum { SAVE_NONE = 0, SAVE_OK, SAVE_SKIPPED, SAVE_FAIL } last_save = SAVE_NONE;
					enum STATUSCODE last_save_err = OK_CONFIG;
					enum STATUSCODE last_skip_reason = OK_CONFIG;
					const int max_consecutive_save_fails = 5;
					do
					{
						session_info_t si = {0};
						status = glitch(&dbg_logger, &si, true);
						if (status == OK_GLITCH_SUCCESS)
						{
							if (si.config_save_failed)
							{
								enum STATUSCODE save_err = glitch_get_last_config_save_status();
								if (save_err == OK_CONFIG)
									save_err = ERR_FLASH_WRITE_FAIL;
								last_save_err = save_err;
								save_fail++;
								consecutive_save_fails++;
								last_save = SAVE_FAIL;
								dbglog("Train glitched, config save FAILED (%08X, fails: %d)\n", save_err, save_fail);
								if (consecutive_save_fails >= max_consecutive_save_fails)
								{
									status = last_save_err;
									leds_set_pattern(&lp_err_firmware);
									break;
								}
							}
							else if (si.config_save_skipped)
							{
								enum STATUSCODE skip_reason = glitch_get_last_config_save_status();
								last_skip_reason = skip_reason;
								trains_left--;
								steps_done++;
								save_skipped++;
								consecutive_save_fails = 0;
								last_save = SAVE_SKIPPED;
								if (skip_reason == ERR_CONFIG_TABLE_FULL)
								{
									skip_table_full++;
									dbglog("Train glitched (table full, skipped); left: %d\n", trains_left);
								}
								else
								{
									dbglog("Train glitched (save skipped: %08X); left: %d\n", skip_reason, trains_left);
								}
							}
							else
							{
								trains_left--;
								steps_done++;
								save_ok++;
								consecutive_save_fails = 0;
								last_save = SAVE_OK;
								leds_override(100, &lp_glitch_done);
								dbglog("Train step ok (saved); steps left: %d\n", trains_left);
							}
						}
					} while (trains_left && status == OK_GLITCH_SUCCESS);

					const char *last_str = "NONE";
					if (last_save == SAVE_OK)
						last_str = "OK";
					else if (last_save == SAVE_SKIPPED)
						last_str = "SKIPPED";
					else if (last_save == SAVE_FAIL)
						last_str = "FAIL";

					dbglog("# Summary: completed=%d/%d, saved=%d, skipped=%d\n",
						steps_done, target_steps, save_ok, save_skipped);
					if (save_fail > 0)
						dbglog("# Save stats: save_failed=%d, last_err=%08X, last_save=%s\n",
							save_fail, last_save_err, last_str);
					else
						dbglog("# Save stats: save_failed=0, last_save=%s\n", last_str);

					if (trains_left == 0 && status == OK_GLITCH_SUCCESS && save_ok > 0 && last_save != SAVE_FAIL)
					{
						dbglog("# Success; training completed (saved=%d, skipped=%d)\n", save_ok, save_skipped);
					}
					else if (trains_left == 0 && status == OK_GLITCH_SUCCESS && save_ok == 0 && save_skipped > 0)
					{
						if (skip_table_full == save_skipped)
							dbglog("# Training finished with 0 saves (table full)\n");
						else if (last_skip_reason != OK_CONFIG)
							dbglog("# Training finished with 0 saves (skipped, last: %08X)\n", last_skip_reason);
						else
							dbglog("# Training finished with 0 saves (save skipped)\n");
					}
					else
					{
						dbglog("# Training ABORTED at %d/%d (status: %08X)\n", steps_done, target_steps, status);
					}
				}
				else
				{
					dbglog("# Training ABORTED: FPGA reset failed (%08X)\n", status);
				}
				if (status == ERR_UNKNOWN_DEVICE)
				{
					dbglog("# Please make sure console is powered on\n");
				}
				break;
			}
			case 'c':
			{
				config_t cfg;
				uint32_t status = config_load(&cfg);
				enum CONFIG_LOAD_SOURCE src = config_get_last_load_source();
				dbglog("# Status: %08X\n", status);
				if (src == CONFIG_SRC_V2)
					dbglog("# Source: v2 (CRC-32 verified)\n");
				else if (src == CONFIG_SRC_LEGACY_VALID)
					dbglog("# Source: legacy v0.7.2 (no CRC until next save)\n");
				else if (src == CONFIG_SRC_LEGACY_CORRUPT)
					dbglog("# Source: legacy slot rejected (incomplete/corrupt)\n");
				if (status == OK_CONFIG)
				{
					dbglog("# Config count: %d\n", cfg.count);
					for (uint32_t i = 0; i < cfg.count; ++i)
						dbglog("# %02d: [%d, %d] %d\n", i, cfg.timings[i].offset, cfg.timings[i].width, cfg.timings[i].success);
				}
				break;
			}
			case 'e':
			{
				dbglog("# Erasing eMMC payload...\n");
				uint32_t status = fpga_reset();
				if (status == OK_FPGA_RESET)
				{
					enum DEVICE_TYPE dt;
					status = wait_for_power_on(&dt);
					if (status == OK_FPGA_RESET)
					{
						status = erase_payload();
						if (status == OK_FLASH_SUCCESS)
							debug_led_blink_success();
					}
					else
					{
						if (status == ERR_UNKNOWN_DEVICE)
							dbglog("# Please make sure console is powered on\n");
						leds_set_pattern(&lp_err_adc);
					}
				}
				else
				{
					leds_set_pattern(&lp_err_fpga);
				}
				dbglog("# Status: %08X\n", status);
				break;
			}
			case 'x':
			{
				systick_irq_disable();
				nvic_irq_disable((uint8_t)USBFS_IRQn);
				nvic_irq_disable((uint8_t)USBFS_WKUP_IRQn);
				leds_off();
				fpga_power_off();
				__disable_irq();
				uint32_t bl_sp = *(volatile uint32_t *)0x08000000U;
				uint32_t bl_entry = *(volatile uint32_t *)0x08000004U;
				SCB->VTOR = 0x08000000U;
				__DSB();
				__ISB();
				__asm volatile(
					"msr msp, %0\n"
					"cpsie i\n"
					"bx %1\n"
					:
					: "r"(bl_sp), "r"(bl_entry)
					: "memory"
				);
				break;
			}
			case 'h':
			{
				dbglog("# Debug menu keys overview\n");
				dbglog("   'v'  Show modchip board info\n");
				dbglog("   'd'  Diagnose single boot\n");
				dbglog("   's'  Boot into SDIO handler\n");
				dbglog("   'b'  Boot OFW\n");
				dbglog("   't'  (Re-)train modchip\n");
				dbglog("   'c'  Show timing configuration table\n");
				dbglog("   'r'  Reset timing configuration table\n");
				dbglog("   'p'  Program eMMC with embedded payload\n");
				dbglog("   'e'  Erase eMMC BOOT0 payload\n");
				dbglog("   'x'  Jump to bootloader\n");
				dbglog("   'h'  Show this help text\n");
				dbglog("# ========================\n");
				break;
			}

			default:
				dbglog("Unrecognized input. Press 'h' for help.\n");
				break;
		}
	}
}