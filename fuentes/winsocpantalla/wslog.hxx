// WINSOC: diagnostico del driver de pantalla escrito en el registro:
//   HKLM\SYSTEM\CurrentControlSet\Services\WinsocPantalla\Diag
// (se lee despues desde el PC con la particion prestada por USB)
#pragma once
static volatile LONG g_WsMsgN;
static BOOLEAN g_WsKey;
static VOID WsEnsureKey()
{
    if (!g_WsKey && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        RtlCreateRegistryKey(RTL_REGISTRY_SERVICES, (PWSTR) L"WinsocPantalla");
        RtlCreateRegistryKey(RTL_REGISTRY_SERVICES, (PWSTR) L"WinsocPantalla\\Diag");
        g_WsKey = TRUE;
    }
}
static VOID WsPutDword(PCWSTR Name, ULONG V)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    WsEnsureKey();
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, (PWSTR) L"WinsocPantalla\\Diag", Name, REG_DWORD, &V, sizeof(V));
}
// Mensajes de error del ejemplo de Microsoft: "Msg_N" = texto, "MsgP_N" = parametro
static VOID WsMsg(const char *Msg, ULONG64 P1, ULONG64 P2)
{
    LONG n = InterlockedIncrement(&g_WsMsgN);
    WCHAR Name[16], Text[160];
    ULONG i;
    if (n > 20 || KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    WsEnsureKey();
    for (i = 0; Msg && Msg[i] && i < 150; i++) Text[i] = (WCHAR) Msg[i];
    Text[i] = 0;
    RtlStringCbPrintfW(Name, sizeof(Name), L"Msg_%02d", n);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, (PWSTR) L"WinsocPantalla\\Diag", Name, REG_SZ, Text, (i + 1) * sizeof(WCHAR));
    RtlStringCbPrintfW(Name, sizeof(Name), L"MsgP_%02d", n);
    RtlStringCbPrintfW(Text, sizeof(Text), L"%I64x %I64x", P1, P2);
    RtlWriteRegistryValue(RTL_REGISTRY_SERVICES, (PWSTR) L"WinsocPantalla\\Diag", Name, REG_SZ, Text, (ULONG) ((wcslen(Text) + 1) * sizeof(WCHAR)));
}
// Resultado de cada llamada de Windows al driver: "<Nombre>" = ultimo estado de error
// o 0 si salio bien; "<Nombre>_n" = cuantas veces se llamo (hasta 1000)
#define WS_STEP_MAX 32
static const char *g_WsStepName[WS_STEP_MAX];
static LONG g_WsStepN[WS_STEP_MAX];
static VOID WsStep(const char *Name, NTSTATUS St)
{
    ULONG i, k;
    WCHAR W[64];
    for (i = 0; i < WS_STEP_MAX && g_WsStepName[i] && g_WsStepName[i] != Name; i++) ;
    if (i == WS_STEP_MAX) return;
    g_WsStepName[i] = Name;
    LONG n = InterlockedIncrement(&g_WsStepN[i]);
    if (n > 3 && NT_SUCCESS(St) && n != 10 && n != 100 && n != 1000) return;   // no saturar el registro
    for (k = 0; Name[k] && k < 50; k++) W[k] = (WCHAR) Name[k];
    W[k] = 0;
    WsPutDword(W, (ULONG) St);
    W[k] = '_'; W[k + 1] = 'n'; W[k + 2] = 0;
    WsPutDword(W, (ULONG) n);
}
