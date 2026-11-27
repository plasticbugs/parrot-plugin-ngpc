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

	Z80_interface.h

//=========================================================================
//---------------------------------------------------------------------------

  History of changes:
  ===================

20 JUL 2002 - neopop_uk
=======================================
- Cleaned and tidied up for the source release

//---------------------------------------------------------------------------
*/

#ifndef __Z80_CONTROL__
#define __Z80_CONTROL__
//=============================================================================


void Z80_reset(void);	// z80 reset

void Z80_irq(void);		// Cause an interrupt
void Z80_nmi(void);		// Cause an NMI
void Z80_power(void);		// (Parrot Cart) 0xB9 was written
void Z80_sync(void);		// (Parrot Cart) the Z80 brought up to now

#define Z80ACTIVE		(ram[0xb9] == 0x55)

// (Parrot Cart) one line's cycles for the Z80 (emulate_frame)
void Z80_line(void);
extern _u32 z80_cycles;

//=============================================================================
#endif
