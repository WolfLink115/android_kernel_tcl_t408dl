/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _SN7326_DECODE_H
#define _SN7326_DECODE_H

#define SN7326_KEY_COUNT 64

static inline unsigned int sn7326_map_scan(unsigned int cell)
{
	return ((cell >> 13) & 0x38) | ((cell >> 12) & 7);
}

static inline unsigned int sn7326_map_code(unsigned int cell)
{
	return cell & 0xfff;
}

static inline unsigned int sn7326_event_scan(unsigned int status)
{
	return status & 0x3f;
}

static inline bool sn7326_event_pressed(unsigned int status)
{
	return status & 0x40;
}

static inline bool sn7326_event_more(unsigned int status)
{
	return status & 0x80;
}

#endif
