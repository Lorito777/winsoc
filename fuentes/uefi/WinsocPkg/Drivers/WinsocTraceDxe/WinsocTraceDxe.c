/** @file
  WINSOC - registro de diagnostico: anota que protocolos/variables pide el
  arrancador del sistema operativo y que le contestamos.  Se guarda en
  memoria (0x9E980000) para leerlo luego.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiLib.h>

#define LOG_BASE  0x9E980000UL
#define LOG_MAX   10000

typedef struct {
  UINT32    Func;
  UINT32    Status;
  GUID      Guid;
  UINT64    Extra;
  UINT64    Ret;
} TRACE_ENTRY;

typedef struct {
  UINT32         Magic;
  UINT32         Count;
  UINT64         Pad;
  TRACE_ENTRY    E[LOG_MAX];
} TRACE_LOG;

#define LOG  ((volatile TRACE_LOG *)LOG_BASE)

STATIC EFI_LOCATE_PROTOCOL          mOrigLocateProtocol;
STATIC EFI_HANDLE_PROTOCOL          mOrigHandleProtocol;
STATIC EFI_OPEN_PROTOCOL            mOrigOpenProtocol;
STATIC EFI_LOCATE_HANDLE_BUFFER     mOrigLocateHandleBuffer;
STATIC EFI_LOCATE_HANDLE            mOrigLocateHandle;
STATIC EFI_LOCATE_DEVICE_PATH       mOrigLocateDevicePath;
STATIC EFI_GET_VARIABLE             mOrigGetVariable;
STATIC EFI_ALLOCATE_PAGES           mOrigAllocatePages;
STATIC EFI_GET_MEMORY_MAP           mOrigGetMemoryMap;
STATIC EFI_ALLOCATE_POOL            mOrigAllocatePool;
STATIC EFI_GET_TIME                 mOrigGetTime;
STATIC EFI_SET_WATCHDOG_TIMER       mOrigSetWatchdogTimer;
STATIC EFI_CREATE_EVENT             mOrigCreateEvent;
STATIC EFI_CREATE_EVENT_EX          mOrigCreateEventEx;
STATIC EFI_GET_NEXT_VARIABLE_NAME   mOrigGetNextVariableName;
STATIC EFI_SET_VARIABLE             mOrigSetVariable;
STATIC EFI_STALL                    mOrigStall;
STATIC EFI_GET_NEXT_MONOTONIC_COUNT mOrigGetNextMonotonicCount;
STATIC EFI_INSTALL_CONFIGURATION_TABLE mOrigInstallConfigurationTable;
STATIC EFI_FREE_PAGES               mOrigFreePages;

STATIC
VOID
Log (
  UINT32          Func,
  EFI_STATUS      Status,
  CONST EFI_GUID  *Guid,
  UINT64          Extra,
  UINT64          Ret
  )
{
  UINT32  N = LOG->Count;

  if (N >= LOG_MAX) {
    return;
  }

  LOG->E[N].Func   = Func;
  LOG->E[N].Status = (UINT32)Status;
  if (Guid != NULL) {
    CopyMem ((VOID *)&LOG->E[N].Guid, Guid, sizeof (GUID));
  } else {
    ZeroMem ((VOID *)&LOG->E[N].Guid, sizeof (GUID));
  }

  LOG->E[N].Extra = Extra;
  LOG->E[N].Ret   = Ret;
  LOG->Count      = N + 1;
}

STATIC EFI_STATUS EFIAPI
TLocateProtocol (EFI_GUID *P, VOID *R, VOID **I)
{
  EFI_STATUS  S = mOrigLocateProtocol (P, R, I);

  Log (1, S, P, 0, (UINT64)RETURN_ADDRESS (0));
  return S;
}

STATIC EFI_STATUS EFIAPI
THandleProtocol (EFI_HANDLE H, EFI_GUID *P, VOID **I)
{
  EFI_STATUS  S = mOrigHandleProtocol (H, P, I);

  Log (2, S, P, (UINT64)(UINTN)H, (UINT64)RETURN_ADDRESS (0));
  return S;
}

STATIC EFI_STATUS EFIAPI
TOpenProtocol (EFI_HANDLE H, EFI_GUID *P, VOID **I, EFI_HANDLE A, EFI_HANDLE C, UINT32 Attr)
{
  EFI_STATUS  S = mOrigOpenProtocol (H, P, I, A, C, Attr);

  Log (3, S, P, (UINT64)(UINTN)H, (UINT64)RETURN_ADDRESS (0));
  return S;
}

STATIC EFI_STATUS EFIAPI
TLocateHandleBuffer (EFI_LOCATE_SEARCH_TYPE T, EFI_GUID *P, VOID *K, UINTN *N, EFI_HANDLE **B)
{
  EFI_STATUS  S = mOrigLocateHandleBuffer (T, P, K, N, B);

  Log (4, S, P, (N != NULL) ? *N : 0, (UINT64)RETURN_ADDRESS (0));
  return S;
}

STATIC EFI_STATUS EFIAPI
TLocateHandle (EFI_LOCATE_SEARCH_TYPE T, EFI_GUID *P, VOID *K, UINTN *Sz, EFI_HANDLE *B)
{
  EFI_STATUS  S = mOrigLocateHandle (T, P, K, Sz, B);

  Log (5, S, P, (Sz != NULL) ? *Sz : 0, (UINT64)RETURN_ADDRESS (0));
  return S;
}

STATIC EFI_STATUS EFIAPI
TLocateDevicePath (EFI_GUID *P, EFI_DEVICE_PATH_PROTOCOL **D, EFI_HANDLE *H)
{
  EFI_STATUS  S = mOrigLocateDevicePath (P, D, H);

  Log (6, S, P, 0, (UINT64)RETURN_ADDRESS (0));
  return S;
}

STATIC EFI_STATUS EFIAPI
TGetVariable (CHAR16 *Name, EFI_GUID *G, UINT32 *A, UINTN *Sz, VOID *D)
{
  EFI_STATUS  S = mOrigGetVariable (Name, G, A, Sz, D);
  UINT64      Packed = 0;
  UINTN       I;

  // primeras 4 letras del nombre en Extra
  for (I = 0; I < 4 && Name != NULL && Name[I] != 0; I++) {
    Packed |= ((UINT64)(Name[I] & 0xFFFF)) << (16 * I);
  }

  Log (7, S, G, Packed, (UINT64)RETURN_ADDRESS (0));
  return S;
}

STATIC EFI_STATUS EFIAPI
TAllocatePages (EFI_ALLOCATE_TYPE T, EFI_MEMORY_TYPE M, UINTN N, EFI_PHYSICAL_ADDRESS *A)
{
  EFI_PHYSICAL_ADDRESS  Req = (A != NULL) ? *A : 0;
  EFI_STATUS            S   = mOrigAllocatePages (T, M, N, A);

  if (EFI_ERROR (S)) {
    Log (8, S, NULL, ((UINT64)T << 56) | ((UINT64)M << 48) | N, Req);
  }

  return S;
}

STATIC EFI_STATUS EFIAPI
TGetMemoryMap (UINTN *Sz, EFI_MEMORY_DESCRIPTOR *M, UINTN *K, UINTN *Ds, UINT32 *V)
{
  EFI_STATUS  S = mOrigGetMemoryMap (Sz, M, K, Ds, V);

  Log (9, S, NULL, (Sz != NULL) ? *Sz : 0, (Ds != NULL) ? *Ds : 0);
  if (!EFI_ERROR (S) && (*Sz <= 0xFFF0)) {
    *(volatile UINT64 *)0x9E9F0000UL = *Sz;
    *(volatile UINT64 *)0x9E9F0008UL = *Ds;
    CopyMem ((VOID *)0x9E9F0010UL, M, *Sz);
  }

  return S;
}

STATIC EFI_STATUS EFIAPI TAllocatePool (EFI_MEMORY_TYPE T, UINTN Sz, VOID **B)
{ EFI_STATUS S = mOrigAllocatePool (T, Sz, B); Log (10, S, NULL, ((UINT64)T << 48) | Sz, (UINT64)RETURN_ADDRESS (0)); return S; }
STATIC EFI_STATUS EFIAPI TGetTime (EFI_TIME *T, EFI_TIME_CAPABILITIES *C)
{ EFI_STATUS S = mOrigGetTime (T, C); Log (11, S, NULL, 0, (UINT64)RETURN_ADDRESS (0)); return S; }
STATIC EFI_STATUS EFIAPI TSetWatchdogTimer (UINTN To, UINT64 Code, UINTN Sz, CHAR16 *D)
{ EFI_STATUS S = mOrigSetWatchdogTimer (To, Code, Sz, D); Log (12, S, NULL, To, (UINT64)RETURN_ADDRESS (0)); return S; }
STATIC EFI_STATUS EFIAPI TCreateEvent (UINT32 Ty, EFI_TPL Tpl, EFI_EVENT_NOTIFY F, VOID *C, EFI_EVENT *E)
{ EFI_STATUS S = mOrigCreateEvent (Ty, Tpl, F, C, E); Log (13, S, NULL, Ty, (UINT64)RETURN_ADDRESS (0)); return S; }
STATIC EFI_STATUS EFIAPI TCreateEventEx (UINT32 Ty, EFI_TPL Tpl, EFI_EVENT_NOTIFY F, CONST VOID *C, CONST EFI_GUID *G, EFI_EVENT *E)
{ EFI_STATUS S = mOrigCreateEventEx (Ty, Tpl, F, C, G, E); Log (14, S, G, Ty, (UINT64)RETURN_ADDRESS (0)); return S; }
STATIC EFI_STATUS EFIAPI TGetNextVariableName (UINTN *Sz, CHAR16 *N, EFI_GUID *G)
{ EFI_STATUS S = mOrigGetNextVariableName (Sz, N, G); Log (15, S, G, 0, (UINT64)RETURN_ADDRESS (0)); return S; }
STATIC EFI_STATUS EFIAPI TSetVariable (CHAR16 *N, EFI_GUID *G, UINT32 A, UINTN Sz, VOID *D)
{ EFI_STATUS S = mOrigSetVariable (N, G, A, Sz, D); UINT64 P = 0; UINTN I;
  for (I = 0; I < 4 && N != NULL && N[I] != 0; I++) { P |= ((UINT64)(N[I] & 0xFFFF)) << (16 * I); }
  Log (16, S, G, P, (UINT64)RETURN_ADDRESS (0)); return S; }
STATIC EFI_STATUS EFIAPI TStall (UINTN Us)
{ EFI_STATUS S = mOrigStall (Us); Log (17, S, NULL, Us, (UINT64)RETURN_ADDRESS (0)); return S; }
STATIC EFI_STATUS EFIAPI TGetNextMonotonicCount (UINT64 *C)
{ EFI_STATUS S = mOrigGetNextMonotonicCount (C); Log (18, S, NULL, 0, (UINT64)RETURN_ADDRESS (0)); return S; }
STATIC EFI_STATUS EFIAPI TInstallConfigurationTable (EFI_GUID *G, VOID *T)
{ EFI_STATUS S = mOrigInstallConfigurationTable (G, T); Log (19, S, G, (UINT64)(UINTN)T, (UINT64)RETURN_ADDRESS (0)); return S; }
STATIC EFI_STATUS EFIAPI TFreePages (EFI_PHYSICAL_ADDRESS A, UINTN N)
{ EFI_STATUS S = mOrigFreePages (A, N); if (EFI_ERROR (S)) { Log (20, S, NULL, A, N); } return S; }

STATIC
VOID
EFIAPI
OnReadyToBoot (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  UINTN  I;

  LOG->Magic = SIGNATURE_32 ('W', 'T', 'R', 'C');
  LOG->Count = 0;

  // Tablas de configuracion disponibles (ACPI, SMBIOS...)
  for (I = 0; I < gST->NumberOfTableEntries; I++) {
    Log (0, 0, &gST->ConfigurationTable[I].VendorGuid, (UINT64)(UINTN)gST->ConfigurationTable[I].VendorTable, 0);
  }

  mOrigLocateProtocol      = gBS->LocateProtocol;
  mOrigHandleProtocol      = gBS->HandleProtocol;
  mOrigOpenProtocol        = gBS->OpenProtocol;
  mOrigLocateHandleBuffer  = gBS->LocateHandleBuffer;
  mOrigLocateHandle        = gBS->LocateHandle;
  mOrigLocateDevicePath    = gBS->LocateDevicePath;
  mOrigAllocatePages       = gBS->AllocatePages;
  mOrigGetMemoryMap        = gBS->GetMemoryMap;
  gBS->LocateProtocol      = TLocateProtocol;
  gBS->HandleProtocol      = THandleProtocol;
  gBS->OpenProtocol        = TOpenProtocol;
  gBS->LocateHandleBuffer  = TLocateHandleBuffer;
  gBS->LocateHandle        = TLocateHandle;
  gBS->LocateDevicePath    = TLocateDevicePath;
  gBS->AllocatePages       = TAllocatePages;
  gBS->GetMemoryMap        = TGetMemoryMap;
  mOrigAllocatePool = gBS->AllocatePool;           gBS->AllocatePool = TAllocatePool;
  mOrigSetWatchdogTimer = gBS->SetWatchdogTimer;   gBS->SetWatchdogTimer = TSetWatchdogTimer;
  mOrigCreateEvent = gBS->CreateEvent;             gBS->CreateEvent = TCreateEvent;
  mOrigCreateEventEx = gBS->CreateEventEx;         gBS->CreateEventEx = TCreateEventEx;
  mOrigStall = gBS->Stall;                         gBS->Stall = TStall;
  mOrigGetNextMonotonicCount = gBS->GetNextMonotonicCount; gBS->GetNextMonotonicCount = TGetNextMonotonicCount;
  mOrigInstallConfigurationTable = gBS->InstallConfigurationTable; gBS->InstallConfigurationTable = TInstallConfigurationTable;
  mOrigFreePages = gBS->FreePages;                 gBS->FreePages = TFreePages;
  gBS->Hdr.CRC32           = 0;
  gBS->CalculateCrc32 (gBS, gBS->Hdr.HeaderSize, &gBS->Hdr.CRC32);

  mOrigGetVariable  = gRT->GetVariable;
  gRT->GetVariable  = TGetVariable;
  mOrigGetTime = gRT->GetTime;                     gRT->GetTime = TGetTime;
  mOrigGetNextVariableName = gRT->GetNextVariableName; gRT->GetNextVariableName = TGetNextVariableName;
  mOrigSetVariable = gRT->SetVariable;             gRT->SetVariable = TSetVariable;
  gRT->Hdr.CRC32    = 0;
  gBS->CalculateCrc32 (gRT, gRT->Hdr.HeaderSize, &gRT->Hdr.CRC32);

  gBS->CloseEvent (Event);
}

EFI_STATUS
EFIAPI
WinsocTraceEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_EVENT  Ev;

  return EfiCreateEventReadyToBootEx (TPL_CALLBACK, OnReadyToBoot, NULL, &Ev);
}
