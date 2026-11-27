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

	bios.h

//=========================================================================
//---------------------------------------------------------------------------

  History of changes:
  ===================

20 JUL 2002 - neopop_uk
=======================================
- Cleaned and tidied up for the source release

18 AUG 2002 - neopop_uk
=======================================
- Moved reset() and biosInstall() to neopop.h

//---------------------------------------------------------------------------
*/

#ifndef __BIOS__
#define __BIOS__
//=============================================================================

// (Parrot Cart) the BIOS image is made at bios_install() (neopop.h: bios)

// the system's date and time for VECT_RTCGET: BCD year (2000 +), month,
// day, hours, minutes, seconds, then (year % 4) << 4 | weekday
void system_rtc(_u8 t[7]);

void iBIOSHLE(void);

void update_rtc(void);

void biosDecode(int function);

//=============================================================================
#endif

