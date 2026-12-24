#include "vbc-phy-v4.h"
#include <stdio.h>
#include <string.h>
/* Emula el estado de vbc_codec en Android para PARLANTES (audio_route.xml: smartpa_p + speaker) y arma los mensajes. */
int main(void)
{
    static struct sprd_vbc_stream_startup_shutdown st; struct snd_pcm_startup_paras *p = &st.startup_para; int i; FILE *f;
    memset(&st, 0, sizeof st);
    st.stream_info.id = VBC_DAI_ID_NORMAL_AP01; st.stream_info.stream = 0;   /* playback */
    p->dac_id = VBC_DA0; p->adc_id = VBC_AD0;
    for (i = 0; i < VBC_MUX_ADC_SOURCE_MAX; i++) { p->adc_source[i].id = i; p->adc_source[i].val = ADC_SOURCE_IIS; }
    for (i = 0; i < VBC_MUX_DAC_OUT_MAX; i++) { p->dac_out[i].id = i; p->dac_out[i].val = DAC_OUT_FROM_IIS; }
    /* init_vbc_codec_data + smartpa_p: DAC0->IIS0, DAC1->IIS1, DAC2->IIS2 */
    p->mux_tx[VBC_MUX_IIS_TX_DAC0].id = VBC_MUX_IIS_TX_DAC0; p->mux_tx[VBC_MUX_IIS_TX_DAC0].val = VBC_IIS_PORT_IIS0;
    p->mux_tx[VBC_MUX_IIS_TX_DAC1].id = VBC_MUX_IIS_TX_DAC1; p->mux_tx[VBC_MUX_IIS_TX_DAC1].val = VBC_IIS_PORT_IIS1;
    p->mux_tx[VBC_MUX_IIS_TX_DAC2].id = VBC_MUX_IIS_TX_DAC2; p->mux_tx[VBC_MUX_IIS_TX_DAC2].val = VBC_IIS_PORT_IIS2;
    /* IIS0 DO=DAC0, IIS1 DO=DAC1, IIS2 DO=DAC2, IIS3 DO=DAC2 (smartpa_p), MST_IIS0 DO=DAC0 (defecto) */
    p->iis_do[VBC_IIS_PORT_IIS0].id = VBC_IIS_PORT_IIS0; p->iis_do[VBC_IIS_PORT_IIS0].val = IIS_DO_VAL_DAC0;
    p->iis_do[VBC_IIS_PORT_IIS1].id = VBC_IIS_PORT_IIS1; p->iis_do[VBC_IIS_PORT_IIS1].val = IIS_DO_VAL_DAC1;
    p->iis_do[VBC_IIS_PORT_IIS2].id = VBC_IIS_PORT_IIS2; p->iis_do[VBC_IIS_PORT_IIS2].val = IIS_DO_VAL_DAC2;
    p->iis_do[VBC_IIS_PORT_IIS3].id = VBC_IIS_PORT_IIS3; p->iis_do[VBC_IIS_PORT_IIS3].val = IIS_DO_VAL_DAC2;
    p->iis_do[VBC_IIS_PORT_MST_IIS0].id = VBC_IIS_PORT_MST_IIS0; p->iis_do[VBC_IIS_PORT_MST_IIS0].val = IIS_DO_VAL_DAC0;
    p->mux_rx[VBC_MUX_IIS_RX_ADC0].id = VBC_MUX_IIS_RX_ADC0; p->mux_rx[VBC_MUX_IIS_RX_ADC0].val = VBC_IIS_PORT_IIS1;
    p->mux_rx[VBC_MUX_IIS_RX_ADC1].id = VBC_MUX_IIS_RX_ADC1; p->mux_rx[VBC_MUX_IIS_RX_ADC1].val = VBC_IIS_PORT_IIS1;
    p->mux_rx[VBC_MUX_IIS_RX_ADC2].id = VBC_MUX_IIS_RX_ADC2; p->mux_rx[VBC_MUX_IIS_RX_ADC2].val = VBC_IIS_PORT_IIS1;
    p->mux_rx[VBC_MUX_IIS_RX_ADC3].id = VBC_MUX_IIS_RX_ADC3; p->mux_rx[VBC_MUX_IIS_RX_ADC3].val = VBC_IIS_PORT_IIS3;
    /* ancho: TX0/TX1 16 bits (smartpa_p), TX2 16 */
    for (i = 0; i < VBC_MUX_IIS_TX_ID_MAX; i++) { p->tx_wd[i].id = i; p->tx_wd[i].value = WD_16BIT; p->tx_lr_mod[i].id = i; p->tx_lr_mod[i].value = LEFT_HIGH; }
    p->rx_wd[0].id = 0; p->rx_wd[0].value = WD_24BIT; p->rx_wd[1].id = 1; p->rx_wd[1].value = WD_24BIT;
    p->rx_wd[2].id = 2; p->rx_wd[2].value = WD_16BIT; p->rx_wd[3].id = 3; p->rx_wd[3].value = WD_16BIT;
    for (i = 0; i < VBC_MUX_IIS_RX_ID_MAX; i++) { p->rx_lr_mod[i].id = i; p->rx_lr_mod[i].value = LEFT_HIGH; }
    /* maestro I2S: MST_SEL_0 interno (smartpa_p), resto externo; maestro habilitado */
    for (i = 0; i < IIS_MST_SEL_ID_MAX; i++) { p->mst_sel_para[i].id = i; p->mst_sel_para[i].mst_type = VBC_MASTER_EXTERNAL; }
    p->mst_sel_para[IIS_MST_SEL_0].mst_type = VBC_MASTER_INTERNAL;
    p->iis_master_para.vbc_startup_reload = 1; p->iis_master_para.enable = 1;
    /* mezcladores: speaker -> MIXER0_DAC0 y MIXER0_DAC1 = INTERCHANGE */
    for (i = 0; i < VBC_MIXER_MAX; i++) { p->mixer_para[i].mixer_id = i; p->mixer_para[i].type = NOT_MIX; }
    p->mixer_para[VBC_MIXER0_DAC0].type = INTERCHANGE; p->mixer_para[VBC_MIXER0_DAC1].type = INTERCHANGE;
    p->voice_record_type = 1;
    f = fopen("startup.bin", "wb"); fwrite(&st, 1, sizeof st, f); fclose(f);
    printf("startup %zu bytes (dac %d IIS0=%d DO_DAC0=%d WD16=%d INTERNAL=%d INTERCHANGE=%d)\n", sizeof st, VBC_DA0, VBC_IIS_PORT_IIS0, IIS_DO_VAL_DAC0, WD_16BIT, VBC_MASTER_INTERNAL, INTERCHANGE);
    return 0;
}
