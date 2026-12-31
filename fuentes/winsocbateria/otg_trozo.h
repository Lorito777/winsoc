static VOID OtgOido(PVOID Ctx, PVOID A, PVOID B)
{
    PDEV_CTX c = (PDEV_CTX)Ctx; UNREFERENCED_PARAMETER(B);
    InterlockedExchange64(&c->OtgHora, (LONG64)KeQueryInterruptTime());
    InterlockedExchange(&c->OtgPide, A ? 1 : 0);
}
// Igual que sgm4154x_charger_enable_otg(): solo el bit 5 de REG01. Voltaje y limite de corriente se dejan como vienen.
static VOID OtgTune(PDEV_CTX c, BOOLEAN fin)
{
    UCHAR v, f = 0, b[2] = { 0x01, 0 }; BOOLEAN quiere; ULONG antes = c->OtgPuesto | c->OtgMal << 1;
    if (!c->ChgOk) return;
    quiere = !fin && c->OtgPide && (LONG64)KeQueryInterruptTime() - c->OtgHora < 100000000LL;
    if (!c->OtgPide) c->OtgMal = 0;                                               // lo desconectaron: se perdona
    // v2.6: tambien manda el voltaje. 3 lecturas seguidas (2 s) por debajo de 3.50 V, o una por debajo de 3.35 V, y se corta (v2.7: antes 3.45 y 3.30).
    // v2.9.5: ya no vuelve solo. Al soltar el USB el voltaje sube siempre (la bateria descansa) y se quedaba prendiendo y apagando.
    // Vuelve cuando desconectan el aparato (y hay 3.60 V y 12 %) o cuando pasa un cargador. El corte de una sola lectura sube de 3.35 a 3.43 V.
    if (c->OtgPuesto && c->mV) {
        c->OtgFlojo = c->mV < 3500 ? c->OtgFlojo + 1 : 0;
        if (c->OtgFlojo >= 3 || c->mV < 3430) { if (!c->OtgPausa) Diag(L"OtgCorteMv", (ULONG)c->mV); c->OtgPausa = 1; }
    }
    if (c->HavePct && c->PctX10 < 80) { c->OtgPausa = 1; }                        // con menos de 8 % no se presta bateria
    if (c->OtgPausa && !c->OtgPuesto && ((!c->OtgPide && c->mV >= 3600 && c->HavePct && c->PctX10 >= 120) || (c->VbusStat != 0 && c->VbusStat != 7 && c->PctX10 >= 80))) { c->OtgPausa = 0; c->OtgFlojo = 0; }
    if (c->OtgPausa) quiere = FALSE;
    if (c->Zona == TB_CALIENTE || c->OtgMal) quiere = FALSE;
    if (!c->OtgPuesto && c->VbusStat != 0) quiere = FALSE;                        // hay un cargador puesto: ya hay corriente
    if (!quiere && !c->OtgPuesto) return;
    if (!ChgRead(c, 0x01, &v)) return;
    if (quiere) {
        if (c->OtgPuesto && ChgRead(c, 0x09, &f) && (f & 0x40)) { c->OtgMal = 1; quiere = FALSE; }      // se paso de corriente o hubo un corto: se apaga hasta que lo desconecten
        else if (!(v & 0x20)) { if (ChgSet(c, 0x01, 0x20, 0x20)) c->OtgPuesto = 1; }
        else if (++c->OtgVuelta % 7 == 0) { b[1] = (UCHAR)(v | 0x40); I2cMsg(c, FALSE, b, 2, TRUE); }    // el perro guardian: si Windows se congela, en 160 s se apaga solo
    }
    if (!quiere && ChgSet(c, 0x01, 0x20, 0x00)) c->OtgPuesto = 0;
    if ((c->OtgPuesto | c->OtgMal << 1) != antes) { Diag(L"Otg", c->OtgPuesto); Diag(L"OtgMal", c->OtgMal); }
}

