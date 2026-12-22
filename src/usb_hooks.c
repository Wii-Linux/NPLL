/*
 * NPLL - USB stack entry points
 *
 * Copyright (C) 2026 Techflash
 *
 * The USB stack is loadable: this is the part which stays, and points into the
 * stack while that's loaded.
 */

#include <npll/drivers.h>
#include <npll/usb.h>
#include <npll/wiimote.h>

void (*USB_Start)(void) = D_Nop;
void (*USB_Shutdown)(void) = D_Nop;
void (*USBHID_PowerOffDRC)(void) = D_Nop;
void (*WM_BluetoothDisconnectAll)(void) = D_Nop;
