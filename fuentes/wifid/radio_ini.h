/*
  WINSOC - lee la configuracion de radio de ESTA tablet (archivos .ini que el instalador saca de su propia particion vendor)
  y la arma en el formato binario del chip Marlin3 (WiFi: 3 secciones; Bluetooth: pskey 160 bytes y radio 252 bytes).
  Aqui NO hay datos de Samsung: solo los nombres de los campos y donde va cada uno.
*/
typedef struct { const char *n; unsigned short off; unsigned char sz, max; } RI_CAMPO;   // nombre, posicion, bytes por valor, cuantos
#define RI_S1 328
#define RI_S2 1464
#define RI_S3 64
#define RI_PS 160
#define RI_RF 252
static const RI_CAMPO kRiW1[] = {
    { "Major", 0, 2, 1 }, { "Minor", 2, 2, 1 }, { "Calib_Bypass", 4, 2, 1 }, { "TxChain_Mask", 6, 1, 1 }, { "RxChain_Mask", 7, 1, 1 },
    { "DPD_LUT_idx", 8, 1, 8 }, { "TPC_Goal_Chain0", 16, 2, 8 }, { "TPC_Goal_Chain1", 32, 2, 8 },
    { "2G_Channel_Chain0", 112, 1, 14 }, { "2G_Channel_Chain1", 126, 1, 14 }, { "5G_Channel_Chain0", 140, 1, 25 }, { "5G_Channel_Chain1", 165, 1, 25 },
    { "11b_Power", 192, 1, 4 }, { "11ag_Power", 196, 1, 8 }, { "11n_Power", 204, 1, 17 }, { "11ac_Power", 221, 1, 20 },
    { "Green_WIFI_offset", 244, 1, 1 }, { "HT40_Power_offset", 245, 1, 1 }, { "VHT40_Power_offset", 246, 1, 1 }, { "VHT80_Power_offset", 247, 1, 1 },
    { "SAR_Power_offset", 248, 1, 1 }, { "Mean_Power_offset", 249, 1, 1 }, { "TPC_mode", 250, 1, 1 }, { "MAGIC_word", 251, 1, 1 },
    { "reg_domain1", 252, 4, 1 }, { "reg_domain2", 256, 4, 1 }, { "BW20M", 260, 1, 39 }, { "BW40M", 299, 1, 21 }, { "BW80M", 320, 1, 6 }, { 0, 0, 0, 0 } };
static const RI_CAMPO kRiW2[] = {
    { "DFS_switch", 1248, 1, 1 }, { "power_save_switch", 1249, 1, 1 }, { "ex-Fem_and_ex-LNA_param_setup", 1250, 1, 1 }, { "rssi_report_diff", 1251, 1, 1 },
    { "address", 1252, 4, 16 }, { "value", 1316, 4, 16 },
    { "bt_performance_cfg0", 1380, 4, 1 }, { "bt_performance_cfg1", 1384, 4, 1 }, { "wifi_performance_cfg0", 1388, 4, 1 }, { "wifi_performance_cfg2", 1392, 4, 1 },
    { "strategy_cfg0", 1396, 4, 1 }, { "strategy_cfg1", 1400, 4, 1 }, { "strategy_cfg2", 1404, 4, 1 }, { "compatibility_cfg0", 1408, 4, 1 }, { "compatibility_cfg1", 1412, 4, 1 },
    { "ant_cfg0", 1416, 4, 1 }, { "ant_cfg1", 1420, 4, 1 }, { "isolation_cfg0", 1424, 4, 1 }, { "isolation_cfg1", 1428, 4, 1 },
    { "reserved_cfg0", 1432, 4, 1 }, { "reserved_cfg1", 1436, 4, 1 }, { "reserved_cfg2", 1440, 4, 1 }, { "reserved_cfg3", 1444, 4, 1 },
    { "reserved_cfg4", 1448, 4, 1 }, { "reserved_cfg5", 1452, 4, 1 }, { "reserved_cfg6", 1456, 4, 1 }, { "reserved_cfg7", 1460, 4, 1 }, { 0, 0, 0, 0 } };
static const RI_CAMPO kRiPs[] = {
    { "device_class", 0, 4, 1 }, { "feature_set", 4, 1, 16 }, { "device_addr", 20, 1, 6 }, { "comp_id", 26, 2, 1 }, { "g_sys_uart0_communication_supported", 28, 1, 1 },
    { "cp2_log_mode", 29, 1, 1 }, { "LogLevel", 30, 1, 1 }, { "g_central_or_perpheral", 31, 1, 1 }, { "Log_BitMask", 32, 2, 1 }, { "super_ssp_enable", 34, 1, 1 },
    { "common_rfu_b3", 35, 1, 1 }, { "common_rfu_w", 36, 4, 2 }, { "le_rfu_w", 44, 4, 2 }, { "lmp_rfu_w", 52, 4, 2 }, { "lc_rfu_w", 60, 4, 2 },
    { "g_wbs_nv_117", 68, 2, 1 }, { "g_wbs_nv_118", 70, 2, 1 }, { "g_nbv_nv_117", 72, 2, 1 }, { "g_nbv_nv_118", 74, 2, 1 }, { "g_sys_sco_transmit_mode", 76, 1, 1 },
    { "audio_rfu_b1", 77, 1, 1 }, { "audio_rfu_b2", 78, 1, 1 }, { "audio_rfu_b3", 79, 1, 1 }, { "audio_rfu_w", 80, 4, 2 },
    { "g_sys_sleep_in_standby_supported", 88, 1, 1 }, { "g_sys_sleep_master_supported", 89, 1, 1 }, { "g_sys_sleep_slave_supported", 90, 1, 1 }, { "power_rfu_b1", 91, 1, 1 }, { "power_rfu_w", 92, 4, 2 },
    { "win_ext", 100, 4, 1 }, { "edr_tx_edr_delay", 104, 1, 1 }, { "edr_rx_edr_delay", 105, 1, 1 }, { "tx_delay", 106, 1, 1 }, { "rx_delay", 107, 1, 1 }, { "bb_rfu_w", 108, 4, 2 },
    { "agc_mode", 116, 1, 1 }, { "diff_or_eq", 117, 1, 1 }, { "ramp_mode", 118, 1, 1 }, { "modem_rfu_b1", 119, 1, 1 }, { "modem_rfu_w", 120, 4, 2 },
    { "BQB_BitMask_1", 128, 4, 1 }, { "BQB_BitMask_2", 132, 4, 1 }, { "bt_coex_threshold", 136, 2, 8 }, { "other_rfu_w", 152, 4, 2 }, { 0, 0, 0, 0 } };
static const RI_CAMPO kRiRf[] = {
    { "g_GainValue_A", 0, 2, 6 }, { "g_ClassicPowerValue_A", 12, 2, 10 }, { "g_LEPowerValue_A", 32, 2, 16 }, { "g_BRChannelpwrvalue_A", 64, 2, 8 }, { "g_EDRChannelpwrvalue_A", 80, 2, 8 }, { "g_LEChannelpwrvalue_A", 96, 2, 8 },
    { "g_GainValue_B", 112, 2, 6 }, { "g_ClassicPowerValue_B", 124, 2, 10 }, { "g_LEPowerValue_B", 144, 2, 16 }, { "g_BRChannelpwrvalue_B", 176, 2, 8 }, { "g_EDRChannelpwrvalue_B", 192, 2, 8 }, { "g_LEChannelpwrvalue_B", 208, 2, 8 },
    { "LE_fix_powerword", 224, 2, 1 }, { "Classic_pc_by_channel", 226, 1, 1 }, { "LE_pc_by_channel", 227, 1, 1 }, { "RF_switch_mode", 228, 1, 1 }, { "Data_Capture_Mode", 229, 1, 1 },
    { "Analog_IQ_Debug_Mode", 230, 1, 1 }, { "RF_common_rfu_b3", 231, 1, 1 }, { "RF_common_rfu_w", 232, 4, 5 }, { 0, 0, 0, 0 } };
static int RiDig(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }
static int RiIgual(const char *a, const char *b, unsigned n) { unsigned i; for (i = 0; i < n; i++) if (!a[i] || a[i] != b[i]) return 0; return a[n] == 0; }
// "Chain0_LUT_3" / "Chain1_149": campos repetidos que se calculan en vez de listarse
static int RiCadena(const char *k, unsigned n, int sec, RI_CAMPO *o)
{
    static const unsigned char can[39] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,36,40,44,48,52,56,60,64,100,104,108,112,116,120,124,128,132,136,140,144,149,153,157,161,165 };
    unsigned c, i, v = 0, p = 7;
    if (n < 8 || k[0] != 'C' || k[1] != 'h' || k[2] != 'a' || k[3] != 'i' || k[4] != 'n' || (k[5] != '0' && k[5] != '1') || k[6] != '_') return 0;
    c = k[5] - '0';
    if (sec == 1) { if (n != 12 || k[7] != 'L' || k[11] < '0' || k[11] > '7') return 0; o->off = (unsigned short)(48 + c * 32 + (k[11] - '0') * 4); o->sz = 1; o->max = 4; return 1; }
    for (; p < n; p++) { if (k[p] < '0' || k[p] > '9') return 0; v = v * 10 + (k[p] - '0'); }
    for (i = 0; i < 39; i++) if (can[i] == v) { o->off = (unsigned short)(c * 624 + i * 16); o->sz = 1; o->max = 16; return 1; }
    return 0;
}
// devuelve cuantos campos lleno. cadenas: 0 no, 1 seccion 1 del WiFi, 2 seccion 2. "sola" (rf_config): copia los bytes tal cual y devuelve cuantos
static int RiLee(const char *t, unsigned len, const RI_CAMPO *tab, int cadenas, const char *sola, unsigned char *out, unsigned outLen)
{
    unsigned p = 0; int llenos = 0;
    while (p < len) {
        unsigned a = p, fin, k; RI_CAMPO tmp; const RI_CAMPO *f = 0; unsigned off, sz, max, j = 0;
        while (p < len && t[p] != '\n' && t[p] != '\r' && t[p]) p++;
        fin = p; if (p < len) p++;
        while (a < fin && (t[a] == ' ' || t[a] == '\t')) a++;
        if (a >= fin || t[a] == '#' || t[a] == '[') continue;
        for (k = a; k < fin && t[k] != '=' && t[k] != ' ' && t[k] != '\t'; k++) ;
        if (sola) { if (!RiIgual(sola, t + a, k - a)) continue; off = 0; sz = 1; max = outLen; }
        else {
            const RI_CAMPO *q; for (q = tab; q->n; q++) if (RiIgual(q->n, t + a, k - a)) { f = q; break; }
            if (!f && cadenas && RiCadena(t + a, k - a, cadenas, &tmp)) f = &tmp;
            if (!f) continue;
            off = f->off; sz = f->sz; max = f->max; }
        while (k < fin && t[k] != '=') k++;
        if (k >= fin) continue;
        for (k++; k < fin && j < max && t[k] != '#'; ) {
            unsigned v = 0, b = 10, i; int neg = 0, d, hay = 0;
            while (k < fin && (t[k] == ' ' || t[k] == '\t' || t[k] == ',')) k++;
            if (k < fin && t[k] == '-') { neg = 1; k++; }
            if (k + 1 < fin && t[k] == '0' && (t[k + 1] | 32) == 'x') { b = 16; k += 2; }
            while (k < fin && (d = RiDig(t[k])) >= 0 && (unsigned)d < b) { v = v * b + (unsigned)d; k++; hay = 1; }
            if (!hay) break;
            if (neg) v = 0u - v;
            if (off + (j + 1) * sz <= outLen) for (i = 0; i < sz; i++) out[off + j * sz + i] = (unsigned char)(v >> (8 * i));
            j++;
        }
        if (sola) return (int)j;
        if (j) llenos++;
    }
    return llenos;
}
