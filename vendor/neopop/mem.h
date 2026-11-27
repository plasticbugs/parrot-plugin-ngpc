//---------------------------------------------------------------------------
// NEOPOP : Emulator as in Dreamland
//
// Copyright (c) 2001-2002 by neopop_uk
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
//	This program is free software; you can redistribute it and/or modify
//	it under the terms of the GNU General Public License as published by
//	the Free Software Foundation; either version 2 of the License, or
//	(at your option) any later version. See also the license.txt file for
//	additional informations.
//---------------------------------------------------------------------------

/*
//---------------------------------------------------------------------------
//=========================================================================

	mem.h

//=========================================================================
//---------------------------------------------------------------------------

  History of changes:
  ===================

20 JUL 2002 - neopop_uk
=======================================
- Cleaned and tidied up for the source release

15 AUG 2002 - neopop_uk
=======================================
- Removed the legacy 'eeprom' variables.

18 AUG 2002 - neopop_uk
=======================================
- Moved RAM_START/RAM_END definition and ram[] declaration to NeoPop.h

//---------------------------------------------------------------------------
*/

#ifndef __MEM__
#define __MEM__
//=============================================================================

#define ROM_START	0x200000
#define ROM_END		0x3FFFFF

#define HIROM_START	0x800000
#define HIROM_END	0x9FFFFF

#define BIOS_START	0xFF0000
#define BIOS_END	0xFFFFFF

void reset_memory(void);

//static inline void* translate_address_read(_u32 address);
//static inline void* translate_address_write(_u32 address);

void dump_memory(_u32 start, _u32 length);

extern BOOL debug_abort_memory;
extern BOOL debug_mask_memory_error_messages;

extern BOOL memory_unlock_flash_write;
extern BOOL memory_flash_error;
extern BOOL memory_flash_command;

extern BOOL eepromStatusEnable;

//=============================================================================

// (Parrot Cart) The loads and stores, inlined everywhere: a read from a
// 64K bank in mem_rd[] (the RAM, the ROM, the BIOS) is one table look-up;
// a write to 0x0100-0x7FFF (the RAM and the Z80's) goes straight in. The
// rest is NeoPop's own (the _slow ones, mem.c). Every store counts in
// mem_writes, the writes that changed something (TLCS900h_interpret.c's
// idle loops: a loop that writes what is there already changes nothing).

extern const _u8* mem_rd[256];
extern _u32 mem_writes;
extern BOOL gfx_pal_dirty, gfx_spr_dirty;	// a palette was written (0x8100-0x83FF)

void mem_map(void);		// mem_rd[] for rom and bios: after they are set
void post_write(_u32 address);

_u8  loadB_slow(_u32 address);
_u16 loadW_slow(_u32 address);
_u32 loadL_slow(_u32 address);
void storeB_slow(_u32 address, _u8 data);
void storeW_slow(_u32 address, _u16 data);
void storeL_slow(_u32 address, _u32 data);

static __always_inline _u8 loadB(_u32 address)
{
	const _u8* b = mem_rd[(address >> 16) & 0xFF];
	if (__builtin_expect(b != NULL, 1))
		return b[address & 0xFFFF];
	return loadB_slow(address);
}

static __always_inline _u16 loadW(_u32 address)
{
	const _u8* b = mem_rd[(address >> 16) & 0xFF];
	if (__builtin_expect(b != NULL, 1))
	{
		_u16 v;
		memcpy(&v, b + (address & 0xFFFF), 2);
		return v;
	}
	return loadW_slow(address);
}

static __always_inline _u32 loadL(_u32 address)
{
	const _u8* b = mem_rd[(address >> 16) & 0xFF];
	if (__builtin_expect(b != NULL, 1))
	{
		_u32 v;
		memcpy(&v, b + (address & 0xFFFF), 4);
		return v;
	}
	return loadL_slow(address);
}

static __always_inline void storeB(_u32 address, _u8 data)
{
	address &= 0xFFFFFF;
	if (__builtin_expect(address - 0x100u < 0x7F00u, 1))
	{
		if (ram[address] != data)
		{
			ram[address] = data;
			mem_writes++;
		}
	}
	else
		storeB_slow(address, data);
}

static __always_inline void storeW(_u32 address, _u16 data)
{
	address &= 0xFFFFFF;
	if (__builtin_expect(address - 0x100u < 0x7EFFu, 1))
	{
		_u16 old;
		memcpy(&old, ram + address, 2);
		if (old != data)
		{
			memcpy(ram + address, &data, 2);
			mem_writes++;
		}
	}
	else
		storeW_slow(address, data);
}

static __always_inline void storeL(_u32 address, _u32 data)
{
	address &= 0xFFFFFF;
	if (__builtin_expect(address - 0x100u < 0x7EFDu, 1))
	{
		_u32 old;
		memcpy(&old, ram + address, 4);
		if (old != data)
		{
			memcpy(ram + address, &data, 4);
			mem_writes++;
		}
	}
	else
		storeL_slow(address, data);
}

//=============================================================================
#endif
