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

#include <string.h>
#include <mmc.h>
#include <fpga.h>
#include <delay.h>
#include <statuscode.h>
#include "mmc_defs.h"
#include "sd.h"

#define R1_ERROR_MASK ( \
	R1_OUT_OF_RANGE | R1_ADDRESS_ERROR | R1_BLOCK_LEN_ERROR | \
	R1_ERASE_SEQ_ERROR | R1_ERASE_PARAM | R1_WP_VIOLATION | \
	R1_CARD_IS_LOCKED | R1_LOCK_UNLOCK_FAILED | R1_COM_CRC_ERROR | \
	R1_ILLEGAL_COMMAND | R1_CARD_ECC_FAILED | R1_CC_ERROR | \
	R1_ERROR | R1_UNDERRUN | R1_OVERRUN | R1_CID_CSD_OVERWRITE | \
	R1_WP_ERASE_SKIP | R1_ERASE_RESET | R1_SWITCH_ERROR)

int crc7(uint8_t *buffer, int size)
{
	uint8_t crc = 0;
	for (int i = 0; i < size; i++)
	{
		uint8_t c = buffer[i];
		for (int j = 0; j < 8; j++)
		{
			crc <<= 1;
			if ((crc ^ c) & 0x80)
				crc ^= 9;
			c <<= 1;
		}
		crc &= 0x7Fu;
	}
	return crc;
}

int mmc_send_command(uint32_t cmd, uint32_t argument, uint32_t *res, uint8_t *io)
{
	uint8_t data[7];
	data[0] = cmd | 0x40;
	uint32_t arg_be = __builtin_bswap32(argument);
	memcpy(&data[1], &arg_be, sizeof(arg_be));
	data[5] = (crc7(data, 5) << 1) | 1;
	data[6] = 1;

	switch (cmd)
	{
		case MMC_READ_SINGLE_BLOCK:
			data[6] = 3;
			break;

		case MMC_WRITE_BLOCK:
			data[6] = 5;
			if (io)
			{
				fpga_select_active_buffer(1);
				fpga_write_buffer(io, 512);
			}
			break;

		case MMC_ALL_SEND_CID:
		case MMC_SEND_CSD:
			data[6] |= 8;
			break;
	}

	fpga_select_active_buffer(0);
	fpga_write_buffer(data, 7);
	fpga_do_mmc_command();
	if (fpga_has_comm_error())
		return -1;

	int retry = 2000;
	while (fpga_read_mmc_flags() & 1)
	{
		if (fpga_has_comm_error())
			return -1;
		if (!--retry)
			return -1;
		delay_us(50);
	}

	fpga_select_active_buffer(0);
	uint8_t tmp[32];
	fpga_read_buffer(tmp, 32);
	if (fpga_has_comm_error())
		return -1;

	if (res)
	{
		// MMC_SEND_CSD?
		if (cmd == MMC_ALL_SEND_CID)
			memcpy(res, &tmp[1], 15);
		else
		{
			uint32_t raw_res;
			memcpy(&raw_res, &tmp[1], sizeof(raw_res));
			*res = __builtin_bswap32(raw_res);
		}
	}

	if (cmd == MMC_READ_SINGLE_BLOCK && io)
	{
		fpga_select_active_buffer(1);
		fpga_read_buffer(io, 512);
		if (fpga_has_comm_error())
			return -1;
	}

	return 0;
}

static uint32_t mmc_wait_ready(uint32_t err_cmd_fail, uint32_t err_state_fail)
{
	uint32_t res = 0;
	int retry = 1000;
	while (retry--)
	{
		if (mmc_send_command(MMC_SEND_STATUS, 2 << 16, &res, 0))
			return err_cmd_fail;

		if (res & R1_ERROR_MASK)
			return err_cmd_fail;

		uint32_t state = R1_CURRENT_STATE(res);
		if (state == R1_STATE_TRAN && (res & R1_READY_FOR_DATA))
			return 0;

		if (state != R1_STATE_PRG && state != R1_STATE_RCV && state != R1_STATE_TRAN)
			return err_state_fail;

		delay_us(100);
	}

	return err_state_fail;
}

uint32_t mmc_initialize(uint8_t *cid)
{
	fpga_reset_device(1);
	if (fpga_has_comm_error())
		return ERR_FPGA_STATUS_FAIL;

	uint32_t res;
	if (mmc_send_command(MMC_GO_IDLE_STATE, 0, 0, 0))
		return ERR_MMC_GO_IDLE_FAILED;

	if (mmc_send_command(MMC_SEND_OP_COND, 0, 0, 0))
		return ERR_MMC_SEND_OP_COND_FAILED;

	int retry = 100;
	while (1)
	{
		if (mmc_send_command(MMC_SEND_OP_COND, SD_OCR_CCS | SD_OCR_VDD_18, &res, 0))
			return ERR_MMC_SEND_OP_COND_FAILED;

		if ((res & 0xFF000000) == (MMC_CARD_BUSY | SD_OCR_CCS))
			break;

		delay_ms(10);
		if (!--retry)
			return ERR_MMC_SEND_OP_COND_FAILED;
	}

	uint32_t cid_res[4] = {0};
	if (mmc_send_command(MMC_ALL_SEND_CID, 0, cid_res, 0))
		return ERR_MMC_SEND_CID_FAILED;

	if (cid)
	{
		memcpy(cid, cid_res, 16);
		cid[15] = (crc7(cid, 15) << 1) | 1;
	}

	if (mmc_send_command(MMC_SET_RELATIVE_ADDR, 2 << 16, &res, 0))
		return ERR_MMC_SET_RELATIVE_ADDR_FAILED;

	if ((res & R1_ERROR_MASK) || R1_CURRENT_STATE(res) != R1_STATE_IDENT)
		return ERR_MMC_STATE_UNEXPECTED_NOT_IDENT;

	if (mmc_send_command(MMC_SEND_CSD, 2 << 16, 0, 0))
		return ERR_MMC_SEND_CSD_FAILED;

	if (mmc_send_command(MMC_SELECT_CARD, 2 << 16, &res, 0))
		return ERR_MMC_SELECT_CARD_FAILED;

	if ((res & R1_ERROR_MASK) || R1_CURRENT_STATE(res) != R1_STATE_STBY)
		return ERR_MMC_STATE_NOT_IDENT_OR_READY;

	if (mmc_send_command(MMC_SEND_STATUS, 2 << 16, &res, 0))
		return ERR_MMC_SEND_STATUS_FAILED;

	if ((res & R1_ERROR_MASK) || R1_CURRENT_STATE(res) != R1_STATE_TRAN)
		return ERR_MMC_STATE_UNEXPECTED_NOT_TRAN1;

	if (mmc_send_command(MMC_SET_BLOCKLEN, 512, &res, 0))
		return ERR_MMC_SET_BLOCKLEN_FAILED;

	if ((res & R1_ERROR_MASK) || R1_CURRENT_STATE(res) != R1_STATE_TRAN)
		return ERR_MMC_STATE_UNEXPECTED_NOT_TRAN2;

	if (mmc_send_command(MMC_SWITCH, (MMC_SWITCH_MODE_WRITE_BYTE << 24) | (EXT_CSD_PART_CONFIG << 16) | (1 << 8), &res, 0))
		return ERR_MMC_SWITCH_FAILED;

	if ((res & R1_ERROR_MASK) || (R1_CURRENT_STATE(res) != R1_STATE_TRAN && R1_CURRENT_STATE(res) != R1_STATE_PRG))
		return ERR_MMC_STATE_UNEXPECTED_NOT_TRAN3;

	return mmc_wait_ready(ERR_MMC_SWITCH_FAILED, ERR_MMC_STATE_UNEXPECTED_NOT_TRAN3);
}

uint32_t mmc_read(uint32_t offset, uint8_t *block)
{
	uint32_t res;
	int ret = mmc_send_command(MMC_READ_SINGLE_BLOCK, offset, &res, block);
	if (ret)
		return ERR_MMC_READ_SINGLE_BLOCK_FAILED;

	if (res & R1_ERROR_MASK)
		return ERR_MMC_READ_SINGLE_BLOCK_FAILED;

	if (R1_CURRENT_STATE(res) != R1_STATE_TRAN)
		return ERR_MMC_STATE_UNEXPECTED_NOT_TRAN4;

	return 0;
}

uint32_t mmc_write(uint32_t offset, const uint8_t *block)
{
	uint32_t res;
	if (mmc_send_command(MMC_WRITE_BLOCK, offset, &res, (uint8_t *) block))
		return ERR_MMC_WRITE_SINGLE_BLOCK_FAILED;

	if (res & R1_ERROR_MASK)
		return ERR_MMC_WRITE_SINGLE_BLOCK_FAILED;

	if (R1_CURRENT_STATE(res) != R1_STATE_TRAN && R1_CURRENT_STATE(res) != R1_STATE_PRG && R1_CURRENT_STATE(res) != R1_STATE_RCV)
		return ERR_MMC_STATE_UNEXPECTED_NOT_TRAN5;

	return mmc_wait_ready(ERR_MMC_WRITE_SINGLE_BLOCK_FAILED, ERR_MMC_STATE_UNEXPECTED_NOT_TRAN5);
}

static uint32_t mmc_write_and_verify(uint32_t sector, const uint8_t *expected, uint8_t *verify_buf)
{
	uint32_t status = mmc_write(sector, expected);
	if (status)
		return status;

	status = mmc_read(sector, verify_buf);
	if (status)
		return status;

	if (memcmp(verify_buf, expected, 512))
		return ERR_MMC_WRITE_SINGLE_BLOCK_FAILED;

	return 0;
}

static const uint8_t *mmc_get_sector_ptr(const uint8_t *buffer, uint32_t byte_len, uint32_t sector_idx, uint8_t *pad_buf)
{
	uint32_t byte_off = sector_idx * 512U;
	uint32_t remaining = (byte_off < byte_len) ? (byte_len - byte_off) : 0;
	if (remaining >= 512U)
		return &buffer[byte_off];

	memset(pad_buf, 0, 512U);
	if (remaining > 0)
		memcpy(pad_buf, &buffer[byte_off], remaining);
	return pad_buf;
}

uint32_t mmc_check_and_if_different_write(uint32_t offset, const uint8_t *buffer, uint32_t len)
{
	uint8_t tmp[512];
	uint8_t pad[512];
	uint32_t num_sectors = (len + sizeof(tmp) - 1) / sizeof(tmp);

	for (uint32_t i = 0; i < num_sectors; i++)
	{
		const uint8_t *expected = mmc_get_sector_ptr(buffer, len, i, pad);
		uint32_t status = mmc_read(offset + i, tmp);
		if (status)
			return status;
		if (memcmp(tmp, expected, sizeof(tmp)))
		{
			status = mmc_write_and_verify(offset + i, expected, tmp);
			if (status)
				return status;
		}
	}

	return 0;
}

#define MAX_PENDING_BCT_REPAIRS 4

static struct
{
	uint8_t active;
	uint32_t offset;
} g_pending_bct_repairs[MAX_PENDING_BCT_REPAIRS];

static int pending_bct_repair_is_set(uint32_t offset)
{
	for (int i = 0; i < MAX_PENDING_BCT_REPAIRS; i++)
	{
		if (g_pending_bct_repairs[i].active && g_pending_bct_repairs[i].offset == offset)
			return 1;
	}
	return 0;
}

static void pending_bct_repair_set(uint32_t offset)
{
	if (pending_bct_repair_is_set(offset))
		return;
	for (int i = 0; i < MAX_PENDING_BCT_REPAIRS; i++)
	{
		if (!g_pending_bct_repairs[i].active)
		{
			g_pending_bct_repairs[i].active = 1;
			g_pending_bct_repairs[i].offset = offset;
			return;
		}
	}
}

static void pending_bct_repair_clear(uint32_t offset)
{
	for (int i = 0; i < MAX_PENDING_BCT_REPAIRS; i++)
	{
		if (g_pending_bct_repairs[i].active && g_pending_bct_repairs[i].offset == offset)
		{
			g_pending_bct_repairs[i].active = 0;
			g_pending_bct_repairs[i].offset = 0;
		}
	}
}

uint32_t mmc_check_and_if_header_different_write_all(uint32_t offset, const uint8_t *buffer, uint32_t len)
{
	uint8_t tmp[512];
	uint8_t pad[512];
	uint32_t num_sectors = (len + sizeof(tmp) - 1) / sizeof(tmp);
	if (num_sectors == 0)
		return 0;

	// Read header sector.
	uint32_t status = mmc_read(offset, tmp);
	if (status)
		return status;

	const uint8_t *hdr_expected = mmc_get_sector_ptr(buffer, len, 0, pad);

	// Skip the 16-byte bad block table header and compare the full remainder of sector 0
	// (256-byte RSA public key + 240-byte reserved zero area), OR force full verification
	// if an earlier repair attempt on this offset failed before completing.
	int needs_repair = pending_bct_repair_is_set(offset) ||
		(memcmp(&tmp[0x10], &hdr_expected[0x10], sizeof(tmp) - 0x10) != 0);

	if (needs_repair)
	{
		pending_bct_repair_set(offset);

		// Write tail sectors first and commit sector 0 last so an interrupted write
		// keeps a non-matching header and is fully retried instead of skipped.
		for (uint32_t i = num_sectors; i > 0; i--)
		{
			uint32_t sec = i - 1;
			const uint8_t *expected = mmc_get_sector_ptr(buffer, len, sec, pad);
			status = mmc_read(offset + sec, tmp);
			if (status)
				return status;
			if (memcmp(tmp, expected, sizeof(tmp)))
			{
				status = mmc_write_and_verify(offset + sec, expected, tmp);
				if (status)
					return status;
			}
		}

		pending_bct_repair_clear(offset);
	}

	return 0;
}

uint32_t mmc_copy(uint32_t dest, uint32_t source, uint32_t len)
{
	uint8_t tmp[512];
	uint8_t verify[512];
	uint32_t num_sectors = (len + sizeof(tmp) - 1) / sizeof(tmp);

	for (uint32_t i = 0; i < num_sectors; i++)
	{
		uint32_t status = mmc_read(source + i, tmp);
		if (status)
			return status;
		status = mmc_write_and_verify(dest + i, tmp, verify);
		if (status)
			return status;
	}

	return 0;
}

uint32_t mmc_erase(uint32_t offset, uint32_t len)
{
	uint8_t zeros[512];
	uint8_t verify[512];
	memset(zeros, 0, sizeof(zeros));
	uint32_t num_sectors = (len + sizeof(zeros) - 1) / sizeof(zeros);

	for (uint32_t i = 0; i < num_sectors; i++)
	{
		uint32_t status = mmc_write_and_verify(offset + i, zeros, verify);
		if (status)
			return status;
	}

	return 0;
}