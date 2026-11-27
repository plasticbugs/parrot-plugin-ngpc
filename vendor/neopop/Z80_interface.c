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

	Z80_interface.c

//=========================================================================
//---------------------------------------------------------------------------

  History of changes:
  ===================

20 JUL 2002 - neopop_uk
=======================================
- Cleaned and tidied up for the source release

25 JUL 2002 - neopop_uk
=======================================
- Added Z80 dma triggering.

22 AUG 2002 - neopop_uk
=======================================
- Added correct DMA chaining behaviour.

2026 - Parrot Cart
=======================================
- The Z80 is the plugin's own (src/ngpz80.c) in place of Marat
	Fayzullin's, whose license isn't the GPL's. It runs a line at a time
	(Z80_line, from emulate_frame), half the TLCS-900h's states, and not
	at all while it is halted with nothing to wake it.

//---------------------------------------------------------------------------
*/

#include "neopop.h"
#include "mem.h"
#include "sound.h"
#include "Z80_interface.h"
#include "TLCS-900h/TLCS900h_registers.h"
#include "interrupt.h"
#include "dma.h"
#include "ngpz80.h"

//=============================================================================
// The Z80's bus past its 4K of RAM (the TLCS-900h's 0x7000-0x7FFF):
// NeoPop's RdZ80() and WrZ80().

uint8_t ngpz80_rd(uint16_t address)
{
	if (address == 0x8000)
		return ram[0xBC];
	return 0;
}

void ngpz80_wr(uint16_t address, uint8_t value)
{
	if (address == 0x8000)
	{
		ram[0xBC] = value;
		return;
	}

	if (address == 0x4001)	{	Write_SoundChipTone(value);	return; }
	if (address == 0x4000)	{	Write_SoundChipNoise(value); return; }

	if (address == 0xC000 && (statusIFF() <= (ram[0x71] & 0x7)))
	{
		interrupt(6); // Z80 Int.

		if (ram[0x007C] == 0x0C)		DMA_update(0);
		else { if (ram[0x007D] == 0x0C)	DMA_update(1);
		else { if (ram[0x007E] == 0x0C)	DMA_update(2);
		else { if (ram[0x007F] == 0x0C)	DMA_update(3);	}}}
	}
}

//=============================================================================

static int z80_owed;		// cycles the Z80 is owed, in half cycles (it runs over a little)
static _u32 z80_hint;		// the TLCS-900h's states into this line the Z80 has been given
_u32 z80_cycles;		// (for the plugin's numbers) cycles run

static void z80_give(_u32 states)
{
	z80_owed += (int)states;	// 3.072 MHz, half the TLCS-900h's 6.144
	if (!Z80ACTIVE)
	{
		z80_owed = 0;
		return;
	}
	if (z80_owed >= 2)
	{
		int ran = ngpz80_run(z80_owed >> 1);
		z80_owed -= ran << 1;
		z80_cycles += (_u32)ran;
	}
}

// the end of a line: the rest of it
void Z80_line(void)
{
	if (z80_hint < TIMER_HINT_RATE)
		z80_give(TIMER_HINT_RATE - z80_hint);
	z80_hint = 0;
}

// (Parrot Cart) The Z80 brought up to the TLCS-900h's time in the line,
// before a write that it answers (0xB9, 0xBA, 0xBC: mem.c's post_write):
// a game that lets the Z80 go and sends it an NMI a few instructions
// later finds it a few instructions into its start, as the Pocket would,
// not still at 0 (Card Fighters' Clash 2 lost its first command so).
void Z80_sync(void)
{
	if (timer_hint > z80_hint && timer_hint < TIMER_HINT_RATE)
	{
		z80_give(timer_hint - z80_hint);
		z80_hint = timer_hint;
	}
}

static BOOL z80_on;		// let run (0xB9 is 0x55), as last seen by Z80_power()

// (Parrot Cart) From a write to 0xB9 (mem.c's post_write). Off, the Z80
// is held in reset, so it starts again at 0 with nothing pending when it
// is let go: a game turns it off, loads a new driver and turns it on.
// NeoPop's Z80 kept its place and took the interrupts that came while it
// was off, which got it back to 0 in the end by luck (a RETI from the
// empty stack).
void Z80_power(void)
{
	const BOOL on = Z80ACTIVE;
	if (on && !z80_on)
		Z80_reset();
	z80_on = on;
}

void Z80_nmi(void)
{
	if (Z80ACTIVE)
		ngpz80.nmi = 1;
}

_u32 z80_irqs;			// (for the plugin's numbers) interrupts raised

void Z80_irq(void)
{
	z80_irqs++;
	// NeoPop's: the interrupt is taken whether the Z80 has them on or not
	if (Z80ACTIVE)
	{
		ngpz80.iff1 = 1;
		ngpz80.irq = 1;
	}
}

void Z80_reset(void)
{
	ngpz80_reset(ram + 0x7000);
	ngpz80.sp.w = 0;		// (NeoPop's)
	z80_owed = 0;
	z80_hint = 0;
	z80_on = Z80ACTIVE;
}

//=============================================================================
