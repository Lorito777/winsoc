/** @file
  WINSOC - los botones de la tablet como teclado para UEFI.

    Subir volumen          -> flecha ARRIBA
    Bajar volumen          -> flecha ABAJO
    Encendido (corto)      -> ENTER
    Subir + Bajar volumen  -> ESC
    Subir vol. + Encendido -> flecha IZQUIERDA (atras en algunos menus)
    Bajar vol. + Encendido -> flecha DERECHA

  La tecla se envia al SOLTAR los botones, asi las combinaciones no
  disparan flechas sueltas.

  Hardware (del device tree de Samsung):
    - Bajar volumen: EIC del PMIC SC2730 (0x280), linea 4, activo en alto
    - Encendido:     EIC del PMIC SC2730 (0x280), linea 1, activo en bajo
    - Subir volumen: GPIO 125 del procesador (0x32070000), activo en bajo

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/SimpleTextInEx.h>
#include <Protocol/DevicePath.h>
#include <Guid/GlobalVariable.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <WinsocIdioma.h>
#include <Library/DevicePathLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiLib.h>
#include <WinsocAdi.h>

#define KEY_UP     BIT0
#define KEY_DOWN   BIT1
#define KEY_POWER  BIT2

// PMIC EIC
#define PMIC_EIC_DATA  0x280
#define PMIC_EIC_DMSK  0x284
#define EIC_VOLDOWN    4
#define EIC_POWER      1

// GPIO del procesador: 16 por banco, 0x80 por banco
#define GPIO_BASE      0x32070000UL
#define GPIO_VOLUP     125
#define GPIO_BANK      (GPIO_BASE + (GPIO_VOLUP / 16) * 0x80)
#define GPIO_BIT       (1U << (GPIO_VOLUP % 16))
#define GPIO_DATA      0x00
#define GPIO_DMSK      0x04
#define GPIO_DIR       0x08
#define GPIO_INEN      0x28

#define POLL_100NS     (200000)         // 20 ms
#define QUEUE_SIZE     32

typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  EFI_DEVICE_PATH_PROTOCOL    End;
} WSC_KEYS_DEVICE_PATH;

STATIC WSC_KEYS_DEVICE_PATH  mDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 }
    },
    { 0x7e1c3a57, 0x4f0b, 0x4d8e, { 0x9a, 0x61, 0x1f, 0x2b, 0x6c, 0x7d, 0x8e, 0x95 }
    }
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 }
  }
};

STATIC EFI_SIMPLE_TEXT_INPUT_PROTOCOL     mTextIn;
STATIC EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  mTextInEx;
STATIC EFI_INPUT_KEY                      mQueue[QUEUE_SIZE];
STATIC UINTN                              mHead, mTail;
STATIC UINT32                             mChord;     // botones tocados desde que todo se solto
STATIC BOOLEAN                            mHwOk;
STATIC BOOLEAN                            mAnula;

#include "TecladoQemu.h"
#define MAX_NOTIFY  16
typedef struct {
  EFI_KEY_NOTIFY_FUNCTION    Fn;
  EFI_INPUT_KEY              Key;
} WSC_NOTIFY;

STATIC WSC_NOTIFY     mNotify[MAX_NOTIFY];
STATIC EFI_INPUT_KEY  mNQueue[QUEUE_SIZE];
STATIC UINTN          mNHead, mNTail;
STATIC EFI_EVENT      mNotifyEvent;

STATIC
VOID
Push (
  UINT16  Scan,
  CHAR16  Unicode
  )
{
  UINTN  Next = (mTail + 1) % QUEUE_SIZE;

  if (Next == mHead) {
    return;   // cola llena
  }

  mQueue[mTail].ScanCode    = Scan;
  mQueue[mTail].UnicodeChar = Unicode;
  mTail                     = Next;

  Next = (mNTail + 1) % QUEUE_SIZE;
  if (Next != mNHead) {
    mNQueue[mNTail].ScanCode    = Scan;
    mNQueue[mNTail].UnicodeChar = Unicode;
    mNTail                      = Next;
    gBS->SignalEvent (mNotifyEvent);
  }
}

STATIC
UINT32
ReadButtons (
  VOID
  )
{
  UINT32  Eic;
  UINT32  Keys = 0;

  if (FixedPcdGetBool (PcdWinsocQemu)) {
    return TecladoQemuLee ();
  }

  if (!mHwOk) {
    return 0;
  }

  if (WscAdiRead (PMIC_EIC_DATA, &Eic)) {
    if (Eic & (1U << EIC_VOLDOWN)) {
      Keys |= KEY_DOWN;
    }

    if (!(Eic & (1U << EIC_POWER))) {
      Keys |= KEY_POWER;
    }
  }

  if (!(MmioRead32 (GPIO_BANK + GPIO_DATA) & GPIO_BIT)) {
    Keys |= KEY_UP;
  }

  return Keys;
}

STATIC
VOID
EFIAPI
PollButtons (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINT32  Keys = ReadButtons ();

  if (Keys != 0) {
    mChord |= Keys;
    return;
  }

  if (mChord == 0) {
    return;
  }

  if (mAnula) {
    mAnula = FALSE;
    mChord = 0;
    return;
  }

  // Todo suelto: decidir que tecla era
  switch (mChord) {
    case KEY_UP:              Push (SCAN_UP, 0);
      break;
    case KEY_DOWN:            Push (SCAN_DOWN, 0);
      break;
    case KEY_POWER:           Push (SCAN_NULL, CHAR_CARRIAGE_RETURN);
      break;
    case KEY_UP | KEY_DOWN:   Push (SCAN_ESC, 0);
      break;
    case KEY_UP | KEY_POWER:  Push (SCAN_LEFT, 0);
      break;
    case KEY_DOWN | KEY_POWER: Push (SCAN_RIGHT, 0);
      break;
    default:                  Push (SCAN_ESC, 0);
      break;
  }

  mChord = 0;
}

STATIC
EFI_STATUS
Pop (
  OUT EFI_INPUT_KEY  *Key
  )
{
  EFI_TPL  OldTpl;

  OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
  if (mHead == mTail) {
    gBS->RestoreTPL (OldTpl);
    return EFI_NOT_READY;
  }

  *Key  = mQueue[mHead];
  mHead = (mHead + 1) % QUEUE_SIZE;
  gBS->RestoreTPL (OldTpl);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
TextInReset (
  IN EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  IN BOOLEAN                         ExtendedVerification
  )
{
  EFI_TPL  Tpl = gBS->RaiseTPL (TPL_NOTIFY);

  mHead  = mTail;                      // v1.2: olvidar lo tecleado, y lo que siga apretado no cuenta hasta que lo suelten
  mAnula = (mChord != 0);
  gBS->RestoreTPL (Tpl);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
TextInRead (
  IN  EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *This,
  OUT EFI_INPUT_KEY                   *Key
  )
{
  if (Key == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  return Pop (Key);
}

STATIC
VOID
EFIAPI
WaitForKey (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  if (mHead != mTail) {
    gBS->SignalEvent (Event);
  }
}

STATIC
EFI_STATUS
EFIAPI
TextInExReset (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN BOOLEAN                            ExtendedVerification
  )
{
  return TextInReset (&mTextIn, ExtendedVerification);
}

STATIC
EFI_STATUS
EFIAPI
TextInExRead (
  IN  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  OUT EFI_KEY_DATA                       *KeyData
  )
{
  EFI_STATUS  Status;

  if (KeyData == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (KeyData, sizeof (*KeyData));
  Status = Pop (&KeyData->Key);
  KeyData->KeyState.KeyShiftState  = EFI_SHIFT_STATE_VALID;
  KeyData->KeyState.KeyToggleState = EFI_TOGGLE_STATE_VALID;
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
TextInExSetState (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN EFI_KEY_TOGGLE_STATE               *KeyToggleState
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
TextInExRegisterNotify (
  IN  EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN  EFI_KEY_DATA                       *KeyData,
  IN  EFI_KEY_NOTIFY_FUNCTION            KeyNotificationFunction,
  OUT VOID                               **NotifyHandle
  )
{
  UINTN  I;

  if ((KeyData == NULL) || (NotifyHandle == NULL) || (KeyNotificationFunction == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  for (I = 0; I < MAX_NOTIFY; I++) {
    if (mNotify[I].Fn == NULL) {
      mNotify[I].Fn  = KeyNotificationFunction;
      mNotify[I].Key = KeyData->Key;
      *NotifyHandle  = &mNotify[I];
      return EFI_SUCCESS;
    }
  }

  return EFI_OUT_OF_RESOURCES;
}

STATIC
EFI_STATUS
EFIAPI
TextInExUnregisterNotify (
  IN EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL  *This,
  IN VOID                               *NotificationHandle
  )
{
  WSC_NOTIFY  *N = NotificationHandle;

  if ((N < &mNotify[0]) || (N >= &mNotify[MAX_NOTIFY])) {
    return EFI_INVALID_PARAMETER;
  }

  N->Fn = NULL;
  return EFI_SUCCESS;
}

// Corre a TPL_CALLBACK: avisa a quien registro "teclas rapidas" (ej. ESC
// para el menu de arranque).
STATIC
VOID
EFIAPI
RunNotifies (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_KEY_DATA  Data;
  UINTN         I;

  while (mNHead != mNTail) {
    ZeroMem (&Data, sizeof (Data));
    Data.Key                     = mNQueue[mNHead];
    Data.KeyState.KeyShiftState  = EFI_SHIFT_STATE_VALID;
    Data.KeyState.KeyToggleState = EFI_TOGGLE_STATE_VALID;
    mNHead                       = (mNHead + 1) % QUEUE_SIZE;
    for (I = 0; I < MAX_NOTIFY; I++) {
      if ((mNotify[I].Fn != NULL) &&
          (mNotify[I].Key.ScanCode == Data.Key.ScanCode) &&
          (mNotify[I].Key.UnicodeChar == Data.Key.UnicodeChar))
      {
        mNotify[I].Fn (&Data);
      }
    }
  }
}

// Agrega nuestros botones a la variable ConIn para que BDS los conecte
// como teclado del sistema.
STATIC
VOID
AddToConIn (
  VOID
  )
{
  EFI_DEVICE_PATH_PROTOCOL  *Old;
  EFI_DEVICE_PATH_PROTOCOL  *New;
  EFI_DEVICE_PATH_PROTOCOL  *Instance;
  EFI_DEVICE_PATH_PROTOCOL  *Walk;
  UINTN                     Size;
  EFI_STATUS                Status;

  GetEfiGlobalVariable2 (L"ConIn", (VOID **)&Old, NULL);
  if (Old != NULL) {
    Walk = Old;
    while ((Instance = GetNextDevicePathInstance (&Walk, &Size)) != NULL) {
      if (CompareMem (Instance, &mDevicePath, sizeof (mDevicePath)) == 0) {
        FreePool (Instance);
        FreePool (Old);
        return;
      }

      FreePool (Instance);
    }
  }

  New    = AppendDevicePathInstance (Old, (EFI_DEVICE_PATH_PROTOCOL *)&mDevicePath);
  Status = gRT->SetVariable (
                  L"ConIn",
                  &gEfiGlobalVariableGuid,
                  EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
                  GetDevicePathSize (New),
                  New
                  );
  DEBUG ((DEBUG_INFO, IDI ("\x01[WINSOC]\x05 Botones agregados a ConIn: %r\n", "\x01[WINSOC]\x05 Buttons added to ConIn: %r\n"), Status));
  if (Old != NULL) {
    FreePool (Old);
  }

  if (New != NULL) {
    FreePool (New);
  }
}

EFI_STATUS
EFIAPI
WinsocKeysEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_EVENT   Timer;
  EFI_HANDLE  Handle;
  UINT32      V;

  if (FixedPcdGetBool (PcdWinsocQemu)) {
    TecladoQemuAbre ();
  }

  if (!FixedPcdGetBool (PcdWinsocQemu)) {
    // Preparar las lineas como entrada (igual que hace Linux al pedirlas)
    mHwOk = WscAdiRead (PMIC_EIC_DMSK, &V);
    if (mHwOk) {
      WscAdiWrite (PMIC_EIC_DMSK, V | (1U << EIC_VOLDOWN) | (1U << EIC_POWER));
    }

    MmioOr32 (GPIO_BANK + GPIO_DMSK, GPIO_BIT);
    MmioAnd32 (GPIO_BANK + GPIO_DIR, ~GPIO_BIT);
    MmioOr32 (GPIO_BANK + GPIO_INEN, GPIO_BIT);

    WscAdiRead (PMIC_EIC_DATA, &V);
    DEBUG ((
      DEBUG_INFO,
      "\x01[WINSOC]\x05 Botones: PMIC %a (EIC=0x%04x), GPIO125=%d ............ %a\n",
      mHwOk ? "OK" : "sin respuesta",
      V,
      (MmioRead32 (GPIO_BANK + GPIO_DATA) & GPIO_BIT) ? 1 : 0,
      mHwOk ? "\x02" "OK" : "\x03" "FALLO"
      ));
  }

  mTextIn.Reset         = TextInReset;
  mTextIn.ReadKeyStroke = TextInRead;
  Status                = gBS->CreateEvent (EVT_NOTIFY_WAIT, TPL_NOTIFY, WaitForKey, NULL, &mTextIn.WaitForKey);
  ASSERT_EFI_ERROR (Status);

  mTextInEx.Reset               = TextInExReset;
  mTextInEx.ReadKeyStrokeEx     = TextInExRead;
  mTextInEx.SetState            = TextInExSetState;
  mTextInEx.RegisterKeyNotify   = TextInExRegisterNotify;
  mTextInEx.UnregisterKeyNotify = TextInExUnregisterNotify;
  Status                        = gBS->CreateEvent (EVT_NOTIFY_WAIT, TPL_NOTIFY, WaitForKey, NULL, &mTextInEx.WaitForKeyEx);
  ASSERT_EFI_ERROR (Status);

  Status = gBS->CreateEvent (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, RunNotifies, NULL, &mNotifyEvent);
  ASSERT_EFI_ERROR (Status);

  Status = gBS->CreateEvent (EVT_TIMER | EVT_NOTIFY_SIGNAL, TPL_NOTIFY, PollButtons, NULL, &Timer);
  ASSERT_EFI_ERROR (Status);
  gBS->SetTimer (Timer, TimerPeriodic, POLL_100NS);

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gEfiDevicePathProtocolGuid,
                  &mDevicePath,
                  &gEfiSimpleTextInProtocolGuid,
                  &mTextIn,
                  &gEfiSimpleTextInputExProtocolGuid,
                  &mTextInEx,
                  NULL
                  );
  ASSERT_EFI_ERROR (Status);

  AddToConIn ();
  return Status;
}
