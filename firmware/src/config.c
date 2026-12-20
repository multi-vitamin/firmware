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
#include <config.h>
#include <statuscode.h>
#include <stddef.h>
#include <string.h>

#define CONFIG_PAGE_A_ADDR 0x0801FC00U
#define CONFIG_PAGE_B_ADDR 0x0801F800U
#define CONFIG_COMMIT_MAGIC 0xC0FFEEEEU

typedef struct
{
	config_t cfg;
	uint32_t seq;
	uint32_t crc32;
	uint32_t commit_magic;
} config_slot_t;

_Static_assert((sizeof(config_slot_t) % 4U) == 0U, "config_slot_t must be word aligned");
_Static_assert((offsetof(config_slot_t, commit_magic) % 4U) == 0U, "commit_magic must be word aligned");
_Static_assert(sizeof(config_slot_t) <= 0x400U, "config_slot_t must fit in one 1KB flash page");

static uint32_t config_crc32(const void *data, size_t len)
{
	const uint8_t *p = (const uint8_t *)data;
	uint32_t crc = 0xFFFFFFFFU;
	for (size_t i = 0; i < len; i++)
	{
		crc ^= p[i];
		for (int b = 0; b < 8; b++)
			crc = (crc >> 1) ^ (0xEDB88320U & (-(crc & 1U)));
	}
	return ~crc;
}

static uint32_t count_valid_timings(const config_t *cfg)
{
	uint32_t i = 0;
	for (; i < 32U; ++i)
	{
		if (cfg->timings[i].width == 0xFF)
			break;
		if (cfg->timings[i].offset == 0xFFFF)
			break;
	}
	return i;
}

static int timing_entry_is_valid(const timing_t *t)
{
	return t->offset != 0xFFFFU && t->width != 0xFFU;
}

static int config_timings_are_valid(const config_t *cfg)
{
	if (cfg->count == 0U || cfg->count > 32U)
		return 0;
	for (uint32_t i = 0; i < cfg->count; i++)
	{
		if (!timing_entry_is_valid(&cfg->timings[i]))
			return 0;
	}
	return 1;
}

static int slot_is_valid_v2(const config_slot_t *slot)
{
	if (slot->commit_magic != CONFIG_COMMIT_MAGIC)
		return 0;
	if (slot->seq == 0U || slot->seq == 0xFFFFFFFFU)
		return 0;
	if (slot->cfg.magic != CONFIG_MAGIC)
		return 0;
	if (!config_timings_are_valid(&slot->cfg))
		return 0;
	uint32_t expected_crc = config_crc32(slot, offsetof(config_slot_t, crc32));
	return slot->crc32 == expected_crc;
}

static enum CONFIG_LOAD_SOURCE g_last_load_source = CONFIG_SRC_NONE;

enum CONFIG_LOAD_SOURCE config_get_last_load_source(void)
{
	return g_last_load_source;
}

static int slot_looks_like_legacy(const config_slot_t *slot)
{
	return slot->cfg.magic == CONFIG_MAGIC &&
		slot->seq == 0xFFFFFFFFU &&
		slot->commit_magic == 0xFFFFFFFFU;
}

static int slot_is_valid_legacy(const config_slot_t *slot)
{
	if (!slot_looks_like_legacy(slot))
		return 0;
	if (slot->cfg.count == 0U || slot->cfg.count > 32U)
		return 0;
	if (slot->cfg.reflash > 1U)
		return 0;
	if (count_valid_timings(&slot->cfg) != slot->cfg.count)
		return 0;
	for (uint32_t i = 0; i < slot->cfg.count; i++)
	{
		if (!timing_entry_is_valid(&slot->cfg.timings[i]))
			return 0;
		if (slot->cfg.timings[i].success == 0U || slot->cfg.timings[i].success == 0xFFFFFFFFU)
			return 0;
	}
	for (uint32_t i = slot->cfg.count; i < 32U; i++)
	{
		if (slot->cfg.timings[i].offset != 0xFFFFU ||
			slot->cfg.timings[i].width != 0xFFU ||
			slot->cfg.timings[i].success != 0xFFFFFFFFU)
			return 0;
	}
	return 1;
}

static uint32_t config_find_active_slot(config_slot_t *out_slot, uint32_t *out_seq)
{
	config_slot_t slot_a, slot_b;
	memcpy(&slot_a, (const void *)CONFIG_PAGE_A_ADDR, sizeof(config_slot_t));
	memcpy(&slot_b, (const void *)CONFIG_PAGE_B_ADDR, sizeof(config_slot_t));

	int valid_a = slot_is_valid_v2(&slot_a);
	int valid_b = slot_is_valid_v2(&slot_b);

	if (valid_a && valid_b)
	{
		g_last_load_source = CONFIG_SRC_V2;
		if ((int32_t)(slot_b.seq - slot_a.seq) > 0)
		{
			if (out_slot)
				*out_slot = slot_b;
			if (out_seq)
				*out_seq = slot_b.seq;
			return CONFIG_PAGE_B_ADDR;
		}
		else
		{
			if (out_slot)
				*out_slot = slot_a;
			if (out_seq)
				*out_seq = slot_a.seq;
			return CONFIG_PAGE_A_ADDR;
		}
	}
	else if (valid_a)
	{
		g_last_load_source = CONFIG_SRC_V2;
		if (out_slot)
			*out_slot = slot_a;
		if (out_seq)
			*out_seq = slot_a.seq;
		return CONFIG_PAGE_A_ADDR;
	}
	else if (valid_b)
	{
		g_last_load_source = CONFIG_SRC_V2;
		if (out_slot)
			*out_slot = slot_b;
		if (out_seq)
			*out_seq = slot_b.seq;
		return CONFIG_PAGE_B_ADDR;
	}
	else if (slot_is_valid_legacy(&slot_a))
	{
		if (out_slot)
			*out_slot = slot_a;
		if (out_seq)
			*out_seq = 0;
		g_last_load_source = CONFIG_SRC_LEGACY_VALID;
		return CONFIG_PAGE_A_ADDR;
	}

	g_last_load_source = slot_looks_like_legacy(&slot_a) ? CONFIG_SRC_LEGACY_CORRUPT : CONFIG_SRC_NONE;
	if (out_seq)
		*out_seq = 0;
	return 0;
}

void config_clear(config_t *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	memset(cfg->timings, 0xFF, sizeof(cfg->timings));
	cfg->magic = 0;
	cfg->count = 0;
	cfg->reflash = 0;
}

enum STATUSCODE config_load(config_t *cfg)
{
	config_slot_t active;
	if (!config_find_active_slot(&active, 0))
	{
		config_clear(cfg);
		return ERR_CONFIG_NOT_FILLED;
	}

	*cfg = active.cfg;
	if (active.commit_magic != CONFIG_COMMIT_MAGIC)
	{
		// Legacy v0.7.2 slot: recompute valid count identically to legacy firmware
		cfg->count = count_valid_timings(cfg);
		cfg->reflash = cfg->reflash ? 1 : 0;
	}

	if (!config_timings_are_valid(cfg))
	{
		config_clear(cfg);
		return ERR_CONFIG_NOT_FILLED;
	}

	return OK_CONFIG;
}

enum STATUSCODE config_add_new(config_t *cfg, glitch_cfg_t *new_cfg)
{
	if (new_cfg->offset == 0xFFFFU || new_cfg->width == 0xFFU)
		return ERR_CONFIG_NOT_FILLED;

	if (cfg->count > 32U)
		cfg->count = 32U;

	for (uint32_t i = 0; i < cfg->count; i++)
	{
		if (new_cfg->offset == cfg->timings[i].offset && new_cfg->width == cfg->timings[i].width)
		{
			cfg->timings[i].success++;
			return OK_CONFIG;
		}
	}

	unsigned int idx = cfg->count;
	if (idx >= 32)
		return ERR_CONFIG_TABLE_FULL;

	cfg->timings[idx].offset = new_cfg->offset;
	cfg->timings[idx].width = new_cfg->width;
	cfg->timings[idx].success = 1;
	cfg->count++;

	return OK_CONFIG;
}

char erase_flash(uint8_t *dest)
{
	fmc_unlock();
	fmc_flag_clear(FMC_FLAG_END | FMC_FLAG_WPERR | FMC_FLAG_PGERR);
	if (fmc_page_erase((uint32_t)dest))
	{
		fmc_flag_clear(FMC_FLAG_END | FMC_FLAG_WPERR | FMC_FLAG_PGERR);
		fmc_lock();
		return 0;
	}

	fmc_flag_clear(FMC_FLAG_END | FMC_FLAG_WPERR | FMC_FLAG_PGERR);
	fmc_lock();
	return 1;
}

char burn_flash(uint8_t *dest, uint8_t *src, uint32_t len)
{
	fmc_unlock();
	fmc_flag_clear(FMC_FLAG_END | FMC_FLAG_WPERR | FMC_FLAG_PGERR);

	for (unsigned int i = 0; i < len; i += 4)
	{
		uint32_t word;
		memcpy(&word, src + i, sizeof(word));
		if (fmc_word_program((uint32_t)dest + i, word))
		{
			fmc_flag_clear(FMC_FLAG_END | FMC_FLAG_WPERR | FMC_FLAG_PGERR);
			fmc_lock();
			return 0;
		}
	}

	fmc_flag_clear(FMC_FLAG_END | FMC_FLAG_WPERR | FMC_FLAG_PGERR);
	fmc_lock();
	return 1;
}

enum STATUSCODE config_save(config_t *cfg)
{
	if (cfg->count > 32U)
		return ERR_CONFIG_TABLE_FULL;
	if (!config_timings_are_valid(cfg))
		return ERR_CONFIG_NOT_FILLED;

	cfg->magic = CONFIG_MAGIC;

	for (uint32_t i = 0; i < cfg->count; i++)
	{
		for (uint32_t j = 0; j < cfg->count; j++)
		{
			if (cfg->timings[i].success > cfg->timings[j].success)
			{
				timing_t tmp = cfg->timings[i];
				cfg->timings[i] = cfg->timings[j];
				cfg->timings[j] = tmp;
			}
		}
	}

	uint32_t active_seq = 0;
	uint32_t active_addr = config_find_active_slot(0, &active_seq);
	// Write initial v2 save to Page B (never used by legacy v0.7.2) when no slot is active
	uint32_t target_addr = (active_addr == CONFIG_PAGE_B_ADDR) ? CONFIG_PAGE_A_ADDR : CONFIG_PAGE_B_ADDR;

	uint32_t next_seq = active_seq + 1U;
	if (next_seq == 0U || next_seq == 0xFFFFFFFFU)
		next_seq = 1U;

	// Build a canonical, zero-padded slot so CRC32 is deterministic
	config_slot_t slot;
	memset(&slot, 0, sizeof(slot));
	memset(slot.cfg.timings, 0xFF, sizeof(slot.cfg.timings));
	slot.cfg.magic = CONFIG_MAGIC;
	slot.cfg.count = cfg->count;
	slot.cfg.reflash = cfg->reflash ? 1 : 0;
	for (uint32_t i = 0; i < cfg->count; i++)
	{
		memset(&slot.cfg.timings[i], 0, sizeof(timing_t));
		slot.cfg.timings[i].offset = cfg->timings[i].offset;
		slot.cfg.timings[i].width = cfg->timings[i].width;
		slot.cfg.timings[i].success = cfg->timings[i].success;
	}
	slot.seq = next_seq;
	slot.crc32 = config_crc32(&slot, offsetof(config_slot_t, crc32));
	slot.commit_magic = CONFIG_COMMIT_MAGIC;

	if (!erase_flash((uint8_t *)target_addr))
		return ERR_FLASH_ERASE_FAIL;

	// Step 1: Write non-0xFFFFFFFF seq FIRST so an interrupted v2 write can NEVER
	// match the legacy v0.7.2 pattern (which requires seq == 0xFFFFFFFF).
	uint32_t seq_off = (uint32_t)offsetof(config_slot_t, seq);
	if (!burn_flash((uint8_t *)(target_addr + seq_off), (uint8_t *)&slot.seq, sizeof(slot.seq)))
		return ERR_FLASH_WRITE_FAIL;

	// Step 2: Write config body and CRC32
	if (!burn_flash((uint8_t *)target_addr, (uint8_t *)&slot.cfg, sizeof(slot.cfg)))
		return ERR_FLASH_WRITE_FAIL;

	uint32_t crc_off = (uint32_t)offsetof(config_slot_t, crc32);
	if (!burn_flash((uint8_t *)(target_addr + crc_off), (uint8_t *)&slot.crc32, sizeof(slot.crc32)))
		return ERR_FLASH_WRITE_FAIL;

	// Step 3: Write commit_magic LAST as atomic commit marker
	uint32_t commit_off = (uint32_t)offsetof(config_slot_t, commit_magic);
	if (!burn_flash((uint8_t *)(target_addr + commit_off), (uint8_t *)&slot.commit_magic, sizeof(slot.commit_magic)))
		return ERR_FLASH_WRITE_FAIL;

	// Verify written slot from flash
	if (memcmp((const void *)target_addr, &slot, sizeof(slot)) != 0)
		return ERR_FLASH_WRITE_FAIL;

	return OK_CONFIG;
}

enum STATUSCODE config_reset()
{
	// Erase the inactive (stale) page first so a failed erase can NEVER
	// destroy the latest active slot and resurrect an older stale config.
	uint32_t active_addr = config_find_active_slot(0, 0);
	uint32_t first_addr = (active_addr == CONFIG_PAGE_A_ADDR) ? CONFIG_PAGE_B_ADDR : CONFIG_PAGE_A_ADDR;
	uint32_t second_addr = (first_addr == CONFIG_PAGE_A_ADDR) ? CONFIG_PAGE_B_ADDR : CONFIG_PAGE_A_ADDR;

	if (!erase_flash((uint8_t *)first_addr))
		return ERR_CONFIG_RESET_FAIL;

	if (!erase_flash((uint8_t *)second_addr))
		return ERR_CONFIG_RESET_FAIL;

	return OK_CONFIG_RESET;
}