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

#include <stdarg.h>
#include <stddef.h>
#include <string.h>
#include <stdint.h>

static void emit_char(char **p_out_buf, char *end, char ch)
{
	if (*p_out_buf < end)
		*((*p_out_buf)++) = ch;
}

static void printnum(char **p_out_buf, char *end, uint32_t value, int base, char fill, int fcnt)
{
	char buf[65];
	static const char digits[] = "0123456789ABCDEFghijklmnopqrstuvwxyz";
	char *p;
	int c = fcnt;

	if (base > 36)
		return;

	p = buf + 64;
	*p = 0;
	do
	{
		c--;
		*--p = digits[value % base];
		value /= base;
	} while (value);

	if (fill != 0)
	{
		while (c > 0 && p > buf)
		{
			*--p = fill;
			c--;
		}
	}

	for (; *p; p++)
		emit_char(p_out_buf, end, *p);
}

int vsnprintf(char *out_buf, size_t max_len, const char *fmt, va_list ap)
{
	if (max_len == 0)
		return 0;

	int fill, fcnt;
	char *p_out_buf = out_buf;
	char *end = out_buf + max_len - 1;

	while(*fmt)
	{
		if(*fmt == '%')
		{
			fmt++;
			fill = 0;
			fcnt = 0;
			if ((*fmt >= '0' && *fmt <= '9') || *fmt == ' ')
			{
				fcnt = *fmt;
				fmt++;
				if (*fmt >= '0' && *fmt <= '9')
				{
					fill = fcnt;
					fcnt = *fmt - '0';
					fmt++;
				}
				else
				{
					fill = ' ';
					fcnt -= '0';
				}
			}
			switch(*fmt)
			{
			case 'c':
				emit_char(&p_out_buf, end, (char)va_arg(ap, uint32_t));
				break;
			case 's':
			{
				char *s = va_arg(ap, char *);
				if (!s)
					s = "(null)";
				for (; *s; s++)
					emit_char(&p_out_buf, end, *s);
				break;
			}
			case 'd':
				printnum(&p_out_buf, end, va_arg(ap, uint32_t), 10, fill, fcnt);
				break;
			case 'p':
			case 'P':
			case 'x':
			case 'X':
				printnum(&p_out_buf, end, va_arg(ap, uint32_t), 16, fill, fcnt);
				break;
			case '%':
				emit_char(&p_out_buf, end, '%');
				break;
			case '\0':
				goto out;
			default:
				emit_char(&p_out_buf, end, '%');
				emit_char(&p_out_buf, end, *fmt);
				break;
			}
		}
		else
			emit_char(&p_out_buf, end, *fmt);
		fmt++;
	}

out:
	*p_out_buf = '\0';

	return (int)(p_out_buf - out_buf);
}

int vsprintf(char *out_buf, const char *fmt, va_list ap)
{
	return vsnprintf(out_buf, (size_t)0x7FFFFFFFU, fmt, ap);
}

int sprintf(char *out_buf, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);

	int ret = vsprintf(out_buf, fmt, ap);

	va_end(ap);

	return ret;
}