// ==================================================
// Include Libs

#include <stdio.h>
#include <stdatomic.h>
#include <soc.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/types.h>

#include <zephyr/logging/log.h>
#define LOG_MODULE_NAME main
static LOG_MODULE_REGISTER(LOG_MODULE_NAME);

#include "ble_simple_impl_zephyr.h"

#include "kernel_sleep.h"

#include <zephyr/drivers/uart.h>

#include "ad5940_app.h"

#include "ad5940_intc0_lock.h"
#include "ad5940_intc1_lock.h"
#include "ad5940_intc0_lock_impl_zephyr.h"
#include "ad5940_intc1_lock_impl_zephyr.h"
#include "ad5940_port_intc0_impl_zephyr.h"
#include "ad5940_port_intc1_impl_zephyr.h"
#include "ad5940_port_reset_impl_zephyr.h"
#include "ad5940_port_spi_impl_zephyr.h"
#include "driver_gpio_impl_zephyr.h"
#include "ad5940_hardware.h"
#include "ad5940_pins_config_impl_zephyr.h"
#include "uart0.h"
#include "watchdog0.h"

// ==================================================
// Buffers

#define AD5940_SEQGEN_BUFFERSIZE 1000
static uint32_t ad5940_SEQGenBuffer[AD5940_SEQGEN_BUFFERSIZE];

#define BLE_PACKET_MAX_LENGTH 256
static uint8_t ble_packet_buffer[BLE_PACKET_MAX_LENGTH];

// ==================================================
// Watch dog timer
#define WDT_HEART_NULL 0

typedef struct
{
    uint16_t heartbeat_count;
    volatile atomic_uint_fast16_t heartbeat_max;
} WDT_HEART;

int WDT_heartbeat(
	WDT_HEART *const heart
)
{
	uint16_t heartbeat_max = atomic_load(&heart->heartbeat_max);
	if(heartbeat_max == WDT_HEART_NULL)
	{
		heart->heartbeat_count = 0;
	}
	else
	{
		heart->heartbeat_count++;
		if(heart->heartbeat_count >= heartbeat_max)
		{
			return 1;
		}
	}
	return 0;
}

// ==================================================
// AD5940 Command/FIFO Task

#define AD5940_COMMAND_PARMA_CALI_OPTION_ADC 1
#define AD5940_COMMAND_PARMA_CALI_OPTION_LPDAC 2
#define AD5940_COMMAND_PARMA_CALI_OPTION_LPTIA 4
#define AD5940_COMMAND_PARMA_CALI_OPTION_HSTIA 8

// Refer to POWER MODES, p. 129 of the datasheet.
#define AD5940_COMMAND_PARMA_PWR_SEL_ACTIVE_HIGH_LOW_POWER_MODE 0
#define AD5940_COMMAND_PARMA_PWR_SEL_LOW_POWER_MODE 1

typedef struct
{
	enum {
		AD5940_COMMAND_PARMA_TASK_FLAG_SHUTDOWN,
		AD5940_COMMAND_PARMA_TASK_FLAG_TEMPERATURE,
		AD5940_COMMAND_PARMA_TASK_FLAG_CA,
		AD5940_COMMAND_PARMA_TASK_FLAG_CV,
		AD5940_COMMAND_PARMA_TASK_FLAG_DPV,
		AD5940_COMMAND_PARMA_TASK_FLAG_EIS,
	} taskFlag :8;

	uint32_t CaliOption :8;

	uint32_t PWRSel :8;

	uint32_t FIFOResultFlag :8;

	AFERefCfg_Type aferef_cfg;
	LPLoopCfg_Type lploop_cfg;
	HSLoopCfg_Type hsloop_cfg;
	DSPCfg_Type dsp_cfg;
	uint32_t AfeCtrlSet;
	
} AD5940_COMMAND_PARMA;

static AD5940_COMMAND_PARMA ad5940_command_param;

static fImpPol_Type ad5940_LPTIA_fImpPol_Type;
static fImpPol_Type ad5940_HSTIA_fImpPol_Type;
static LPDACPara_Type ad5940_LPDACPara;

#define AD5940_SettleTime10us 1E3
#define AD5940_TimeOut10us 1E3

static float VRef1p11;
static float VRef1p82;
static float fRcal;

// --------------------------------------------------

#define AD5940_FIFO_BUFFERSIZE 50
static uint32_t ad5940_FIFOBuffer[AD5940_FIFO_BUFFERSIZE];

static uint32_t ad5940_fifo_task_FIFOIndex = 0;
volatile static atomic_uint_fast32_t ad5940_fifo_task_FIFOLen = 0;

#define AD5940_FIFO_TASK_RESULT_FLAG_TEMPERATURE 1
#define AD5940_FIFO_TASK_RESULT_FLAG_LPTIA_VOLT_TO_CURRENT 2
#define AD5940_FIFO_TASK_RESULT_FLAG_HSTIA_VOLT_TO_CURRENT 4
volatile static atomic_uint_fast8_t ad5940_fifo_task_result_flag = 0;

// ==================================================
// AD5940 COMMAND TASK

static k_tid_t ad5940_command_task_tid;
static struct k_thread ad5940_command_task_thread;
K_THREAD_STACK_DEFINE(ad5940_command_task_stack, 16384);

static WDT_HEART ad5940_command_task_heart = {
	.heartbeat_count = 0,
	.heartbeat_max = WDT_HEART_NULL,
};

static K_MUTEX_DEFINE(_mutex_ad5940_command_task_access_param);

static K_MUTEX_DEFINE(_mutex_ad5940_command_task_trigger);
static K_CONDVAR_DEFINE(_condvar_ad5940_command_task_trigger);

int ad5940_command_task_init_impl_zephyr(void)
{
    int err = 0;

    err = k_mutex_init(&_mutex_ad5940_command_task_access_param);
    if(err) return err;

    err = k_mutex_init(&_mutex_ad5940_command_task_trigger);
    if(err) return err;
    err = k_condvar_init(&_condvar_ad5940_command_task_trigger);
    if(err) return err;

    return 0;
}

int ad5940_command_task_get_access_param_lock(void)
{
    k_mutex_lock(&_mutex_ad5940_command_task_access_param, K_FOREVER);
    return 0;
}

int ad5940_command_task_release_access_param_lock(void)
{
    k_mutex_unlock(&_mutex_ad5940_command_task_access_param);
    return 0;
}

int ad5940_command_task_wait(void)
{
    k_mutex_lock(&_mutex_ad5940_command_task_trigger, K_FOREVER);
    k_condvar_wait(&_condvar_ad5940_command_task_trigger, &_mutex_ad5940_command_task_trigger, K_FOREVER);
    k_mutex_unlock(&_mutex_ad5940_command_task_trigger);
    return 0;
}

int ad5940_command_task_trigger(void)
{
    k_mutex_lock(&_mutex_ad5940_command_task_trigger, K_FOREVER);
    k_condvar_broadcast(&_condvar_ad5940_command_task_trigger);
    k_mutex_unlock(&_mutex_ad5940_command_task_trigger);
    return 0;
}

#include "ad5940_app_recommand.h"
int ad5940_command_task_run(void)
{
    int err = 0;
	for (;;) {
        err = ad5940_command_task_wait();
		atomic_store(&ad5940_command_task_heart.heartbeat_max, 7);
		AD5940_COMMAND_PARMA param;
		memcpy(&param, &ad5940_command_param, sizeof(AD5940_COMMAND_PARMA));
		printk("ad5940_command_task_run\n");

		// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
		// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
		// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
		// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
		// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
		// LPDAC to LPTIA
		param.lploop_cfg.LpAmpCfg.LpTiaRtia = LPTIARTIA_10K;
		param.lploop_cfg.LpAmpCfg.LpTiaRload = LPTIARLOAD_3K6;

		param.taskFlag = AD5940_COMMAND_PARMA_TASK_FLAG_DPV;

		param.CaliOption = AD5940_COMMAND_PARMA_CALI_OPTION_ADC
		| AD5940_COMMAND_PARMA_CALI_OPTION_LPDAC
		| AD5940_COMMAND_PARMA_CALI_OPTION_LPTIA;

		// param.PWRSel = AD5940_COMMAND_PARMA_PWR_SEL_LOW_POWER_MODE;
		param.PWRSel = AD5940_COMMAND_PARMA_PWR_SEL_ACTIVE_HIGH_LOW_POWER_MODE;

		param.FIFOResultFlag = AD5940_FIFO_TASK_RESULT_FLAG_LPTIA_VOLT_TO_CURRENT;

		param.AfeCtrlSet = LPDAC2LPTIA_AfeCtrlSet;

		LPDAC2LPTIA_AFERefCfg(&param.aferef_cfg);

		LPDAC2LPTIA_LPDACCfg_Type(&param.lploop_cfg.LpDacCfg);
		param.lploop_cfg.LpDacCfg.DacData12Bit = 0;
		param.lploop_cfg.LpDacCfg.DacData6Bit = 0;
		param.lploop_cfg.LpDacCfg.LpDacRef = LPDACREF_2P5;
		param.lploop_cfg.LpDacCfg.LpDacSrc = LPDACSRC_MMR;

		// param.lploop_cfg.LpAmpCfg.LpTiaRtia = LPTIARTIA_10K;
		LPDAC2LPTIA_LPAmpCfg_Type(&param.lploop_cfg.LpAmpCfg, param.lploop_cfg.LpAmpCfg.LpTiaRtia);
		param.lploop_cfg.LpAmpCfg.LpAmpPwrMod = LPAMPPWR_NORM;
		param.lploop_cfg.LpAmpCfg.LpTiaRf = LPTIARF_SHORT;
		// param.lploop_cfg.LpAmpCfg.LpTiaRload = LPTIARLOAD_3K6;

		param.hsloop_cfg.HsDacCfg = (HSDACCfg_Type) {0};
		param.hsloop_cfg.HsTiaCfg = (HSTIACfg_Type) {0};
		param.hsloop_cfg.SWMatCfg = (SWMatrixCfg_Type) {0};
		param.hsloop_cfg.WgCfg = (WGCfg_Type){0};

		param.dsp_cfg = (DSPCfg_Type) {
			.ADCBaseCfg = {
				.ADCMuxN = ADCMUXN_LPTIA0_N,
				.ADCMuxP = ADCMUXP_LPTIA0_P,
				.ADCPga = ADCPGA_1,
			},
			.ADCDigCompCfg = {0},
			.ADCFilterCfg = {
				.ADCAvgNum = ADCAVGNUM_16,
				.ADCSinc2Osr = ADCSINC2OSR_22,
				.ADCSinc3Osr = ADCSINC3OSR_4,	// ` It is recommended to use a decimation rate of 4.` p. 57 of the datasheet.
				.BpNotch = bTRUE,
				.BpSinc3 = bFALSE,
				// .DFTClkEnable
				// .Sinc2NotchClkEnable,
				.Sinc2NotchEnable = bTRUE,
				// .Sinc3ClkEnable
			},
			.DftCfg = {
				.DftNum = DFTNUM_16,
				.DftSrc = DFTSRC_SINC2NOTCH,
				.HanWinEn = bTRUE,
			},
			.StatCfg = {0},
		};
		// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
		// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
		// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
		// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
		// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
		
		// Shutdown
		{
			switch (param.taskFlag)
			{
			case AD5940_COMMAND_PARMA_TASK_FLAG_SHUTDOWN:
				/* Stop Wupt right now */
				AD5940_WUPTCtrl(bFALSE);
				/* There is chance this operation will fail because sequencer could put AFE back 
				to hibernate mode just after waking up.*/
				AD5940_WUPTCtrl(bFALSE);
				/* For detailed reference on the chip's shutdown procedure, see page 129 of the datasheet.*/
				AD5940_ShutDownS();

				atomic_store(&ad5940_fifo_task_FIFOLen, 0);
				atomic_store(&ad5940_command_task_heart.heartbeat_max, WDT_HEART_NULL);
				printk("ad5940_command_task_run: AD5940_COMMAND_PARMA_TASK_FLAG_SHUTDOWN\n");
				continue;
			default:
				break;
			}
		}

		VRef1p11 = 1.11F;
		VRef1p82 = 1.82F;
		fRcal = AD5940_fRcal;

		float AdcClkFreq;
		float SysClkFreq;
		float RatioSys2AdcClk;
		float LFOSCFreq;

		// Config FIFO
		{
			/* Wakeup AFE by read register, read 10 times at most */
			if(AD5940_WakeUp(10) > 10) return AD5940ERR_WAKEUP;  /* Wakeup Failed */

			/**
			 * Before the application begins, INT are used for configuring parameters.
			 * Therefore, they should not be used during the configuration process itself.
			 */
			AD5940_GPIOClr();

			SEQCfg_Type seq_cfg = {
				.SeqMemSize = SEQMEMSIZE_4KB,
				.SeqBreakEn = bFALSE,
				.SeqIgnoreEn = bTRUE,
				.SeqCntCRCClr = bTRUE,
				.SeqEnable = bFALSE,
				.SeqWrTimer = 0,
			};
			AD5940_SEQCfg(&seq_cfg);

			FIFOCfg_Type fifo_cfg = {
				.FIFOEn = bFALSE,
				.FIFOMode = FIFOMODE_FIFO,
				.FIFOSize = FIFOSIZE_2KB,
			};
			AD5940_FIFOCfg(&fifo_cfg);    /* Wakeup AFE by read register, read 10 times at most */

			printk("ad5940_command_task_run: Config FIFO.\n");
		}

		// Config Clk
		{
			CLKCfg_Type pClkCfg;
			switch (param.PWRSel)
			{
			case AD5940_COMMAND_PARMA_PWR_SEL_ACTIVE_HIGH_LOW_POWER_MODE:
			{
				float freq;
				switch (param.taskFlag)
				{
				case AD5940_COMMAND_PARMA_TASK_FLAG_CA:
				case AD5940_COMMAND_PARMA_TASK_FLAG_CV:
				case AD5940_COMMAND_PARMA_TASK_FLAG_DPV:
					freq = 0.0;
					break;
				case AD5940_COMMAND_PARMA_TASK_FLAG_EIS:
					// TODO
					break;
				default:
					break;
				}
				#if defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL) || defined(CONFIG_VIRUS_DETECTOR)
				BoolFlag HFXTALEn = bFALSE;
				#endif
				BoolFlag LFOSCEn = bTRUE;
				FreqParams_Type freq_params;
				CLKCfg_Type pClkCfg;
				BoolFlag HanWinEn;
				uint32_t AfePwr;
				uint32_t AfeBw;
				uint32_t HsDacUpdateRate;
				uint32_t ADCRate;
				AD5940_ADCIMPCheckFreq(
					freq,
					HFXTALEn,
					LFOSCEn,
					&freq_params,
					&pClkCfg,
					&HanWinEn,
					&AfePwr,
					&AfeBw,
					&HsDacUpdateRate,
					&ADCRate,
					&AdcClkFreq,
					&SysClkFreq,
					&RatioSys2AdcClk
				);
				printk("freq_params.ADCSinc2Osr: %d\n", freq_params.ADCSinc2Osr);
				printk("freq_params.ADCSinc3Osr: %d\n", freq_params.ADCSinc3Osr);
				printk("freq_params.DftNum: %d\n", freq_params.DftNum);
				printk("freq_params.DftSrc: %d\n", freq_params.DftSrc);
				printk("freq_params.HighPwrMode: %d\n", freq_params.HighPwrMode);
				printk("freq_params.NumClks: %d\n", freq_params.NumClks);
				printk("pClkCfg.ADCClkDiv: %d\n", pClkCfg.ADCClkDiv);
				printk("pClkCfg.ADCCLkSrc: %d\n", pClkCfg.ADCCLkSrc);
				printk("pClkCfg.SysClkDiv: %d\n", pClkCfg.SysClkDiv);
				printk("pClkCfg.SysClkSrc: %d\n", pClkCfg.SysClkSrc);
				printk("pClkCfg.HFOSCEn: %d\n", pClkCfg.HFOSCEn);
				printk("pClkCfg.HfOSC32MHzMode: %d\n", pClkCfg.HfOSC32MHzMode);
				printk("pClkCfg.HFXTALEn: %d\n", pClkCfg.HFXTALEn);
				printk("pClkCfg.LFOSCEn: %d\n", pClkCfg.LFOSCEn);
				printk("HanWinEn: %d\n", HanWinEn);
				printk("AfePwr: %d\n", AfePwr);
				printk("AfeBw: %d\n", AfeBw);
				printk("HsDacUpdateRate: %d\n", HsDacUpdateRate);
				printk("ADCRate: %d\n", ADCRate);
				pClkCfg = (CLKCfg_Type) {
					.ADCClkDiv = pClkCfg.ADCClkDiv,
					.ADCCLkSrc = pClkCfg.ADCCLkSrc,
					.HfOSC32MHzMode = pClkCfg.HfOSC32MHzMode,
					.HFOSCEn = pClkCfg.HFOSCEn,
					.HFXTALEn = pClkCfg.HFXTALEn,
					.LFOSCEn = pClkCfg.LFOSCEn,
					.SysClkDiv = pClkCfg.SysClkDiv,
					.SysClkSrc = pClkCfg.SysClkSrc,
				};
				param.dsp_cfg.ADCFilterCfg.ADCSinc2Osr = freq_params.ADCSinc2Osr;
				param.dsp_cfg.ADCFilterCfg.ADCSinc3Osr = freq_params.ADCSinc3Osr;
				param.dsp_cfg.DftCfg.DftNum = freq_params.DftNum;
				param.dsp_cfg.DftCfg.DftSrc = freq_params.DftSrc;
				// freq_params.HighPwrMode;
				// freq_params.NumClks;
				param.dsp_cfg.DftCfg.HanWinEn = HanWinEn;
				AD5940_AFEPwrBW(AfePwr, AfeBw);
				param.hsloop_cfg.HsDacCfg.HsDacUpdateRate = HsDacUpdateRate;
				param.dsp_cfg.ADCFilterCfg.ADCRate = ADCRate;
				break;
			}
			case AD5940_COMMAND_PARMA_PWR_SEL_LOW_POWER_MODE:
			{
				AD5940_LPModeEnS(bTRUE);
				printk("ad5940_command_task_run: AD5940_LPModeEnS\n");
				AD5940_LPModeClkS(LPMODECLK_LFOSC);
				printk("ad5940_command_task_run: AD5940_LPModeClkS\n");
				AD5940_LPModeCtrlS(LPMODECTRL_HFOSCEN|LPMODECTRL_ALDOPWR);
				printk("ad5940_command_task_run: AD5940_LPModeCtrlS\n");

				// ADCCLKSRC_LFOSC is disabled in ad5940.h, so HFOSC should be used to supply ADCCLKSrc.
				pClkCfg = (CLKCfg_Type) {
					.ADCClkDiv = ADCCLKDIV_1,
					.ADCCLkSrc = ADCCLKSRC_HFOSC,
					.HfOSC32MHzMode = bFALSE,
					.HFOSCEn = bTRUE,
					#if defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL) || defined(CONFIG_VIRUS_DETECTOR)
					.HFXTALEn = bFALSE,
					#endif
					.LFOSCEn = bTRUE,
					.SysClkDiv = SYSCLKDIV_1,
					.SysClkSrc = SYSCLKSRC_LFOSC,
				};
				AdcClkFreq = 1.6E7;
				SysClkFreq = 3.2E4;

				// Set recommanded config
				param.dsp_cfg.ADCFilterCfg.ADCRate = ADCRATE_800KHZ;
				break;
			}
			default:
				break;
			}

			AD5940_CLKCfg(&pClkCfg);
			printk("ad5940_command_task_run: Config Clk\n");
		}

		// Calibration
		{
			float fFreq;
			AD5940_fFreqCal(
				AdcClkFreq,
				3,
				param.dsp_cfg.DftCfg.DftNum,
				param.dsp_cfg.ADCFilterCfg.ADCSinc2Osr,
				param.dsp_cfg.ADCFilterCfg.ADCSinc3Osr,
				&fFreq
			);

			if(param.CaliOption & AD5940_COMMAND_PARMA_CALI_OPTION_ADC)
			{
				ADCPGACal_Type ADCPGACal = (ADCPGACal_Type) {
					.AdcClkFreq = AdcClkFreq,
					.ADCPga = param.dsp_cfg.ADCBaseCfg.ADCPga,
					.ADCSinc2Osr = param.dsp_cfg.ADCFilterCfg.ADCSinc2Osr,
					.ADCSinc3Osr = param.dsp_cfg.ADCFilterCfg.ADCSinc3Osr,
					.PGACalType = PGACALTYPE_OFFSETGAIN,
					.SysClkFreq = SysClkFreq,
					.TimeOut10us = AD5940_TimeOut10us,
					.VRef1p11 = VRef1p11,
					.VRef1p82 = VRef1p82,
				};
				err = AD5940_ADCPGACal(&ADCPGACal);
				if(err) return err;
				printk("AD5940_ADCPGACal err: %d\n", err);
			}

			if(param.CaliOption & AD5940_COMMAND_PARMA_CALI_OPTION_LPTIA)
			{
				LPTIAOffsetCal_Type LPTIAOffsetCal = (LPTIAOffsetCal_Type) {
					.AdcClkFreq = AdcClkFreq,
					.ADCPga = param.dsp_cfg.ADCBaseCfg.ADCPga,
					.ADCSinc2Osr = param.dsp_cfg.ADCFilterCfg.ADCSinc2Osr,
					.ADCSinc3Osr = param.dsp_cfg.ADCFilterCfg.ADCSinc3Osr,
					.DacData12Bit = 0,
					.DacData6Bit = 0,
					.LpAmpPwrMod = param.lploop_cfg.LpAmpCfg.LpAmpPwrMod,
					.LpAmpSel = LPAMP0,
					.LpDacVzeroMux = LPDACVZERO_12BIT,
					.LpTiaRtia = param.lploop_cfg.LpAmpCfg.LpTiaRtia,
					.LpTiaSW = 0,
					.SettleTime10us = AD5940_SettleTime10us,
					.SysClkFreq = SysClkFreq,
					.TimeOut10us = AD5940_TimeOut10us,
				};
				err = AD5940_LPTIAOffsetCal(&LPTIAOffsetCal);
				printk("AD5940_LPTIAOffsetCal: %d\n", err);
				if(err) return err;

				LPRTIACal_Type LPRTIACal = (LPRTIACal_Type) {
					.AdcClkFreq = AdcClkFreq,
					.ADCSinc2Osr = param.dsp_cfg.ADCFilterCfg.ADCSinc2Osr,
					.ADCSinc3Osr = param.dsp_cfg.ADCFilterCfg.ADCSinc3Osr,
					.bPolarResult = bTRUE,
					#if defined(CONFIG_VIRUS_DETECTOR)
					.bWithCtia = bTRUE,
					#endif
					#if defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL)
					.bWithCtia = bFALSE,
					#endif
					.DftCfg = param.dsp_cfg.DftCfg,
					.fFreq = fFreq,
					.fRcal = fRcal,
					.LpAmpPwrMod = param.lploop_cfg.LpAmpCfg.LpAmpPwrMod,
					.LpAmpSel = LPAMP0,
					.LpTiaRtia = param.lploop_cfg.LpAmpCfg.LpTiaRtia,
					.SysClkFreq = SysClkFreq,
				};
				err = AD5940_LPRtiaCal(
					&LPRTIACal, 
					&ad5940_LPTIA_fImpPol_Type
				);
				printk("AD5940_LPRtiaCal err: %d\n", err);
				printk("AD5940_LPRtiaCal err: %f\n", ad5940_LPTIA_fImpPol_Type.Magnitude);
				printk("AD5940_LPRtiaCal err: %f\n", ad5940_LPTIA_fImpPol_Type.Phase);
				if(err) return err;
			}

			if(param.CaliOption & AD5940_COMMAND_PARMA_CALI_OPTION_HSTIA)
			{
				HSRTIACal_Type HSRTIACal = (HSRTIACal_Type) {
					.AdcClkFreq = AdcClkFreq,
					.ADCSinc2Osr = param.dsp_cfg.ADCFilterCfg.ADCSinc2Osr,
					.ADCSinc3Osr = param.dsp_cfg.ADCFilterCfg.ADCSinc3Osr,
					.bPolarResult = bTRUE,
					.DftCfg = param.dsp_cfg.DftCfg,
					.fFreq = fFreq,
					.fRcal = AD5940_fRcal,
					.HsTiaCfg = param.hsloop_cfg.HsTiaCfg,
					.SysClkFreq = SysClkFreq,
				};
				err = AD5940_HSRtiaCal(
					&HSRTIACal, 
					&ad5940_HSTIA_fImpPol_Type
				);
				printk("AD5940_HSRtiaCal err: %d\n", err);
				printk("AD5940_HSRtiaCal err: %f\n", ad5940_HSTIA_fImpPol_Type.Magnitude);
				printk("AD5940_HSRtiaCal err: %f\n", ad5940_HSTIA_fImpPol_Type.Phase);
				if(err != AD5940ERR_OK) return err;
			}

			if(param.CaliOption & AD5940_COMMAND_PARMA_CALI_OPTION_LPDAC)
			{
				LPDACCal_Type LPDACCal = {
					.AdcClkFreq = AdcClkFreq,
					.ADCRefVolt = VRef1p82,
					.ADCSinc2Osr = param.dsp_cfg.ADCFilterCfg.ADCSinc2Osr,
					.ADCSinc3Osr = param.dsp_cfg.ADCFilterCfg.ADCSinc3Osr,
					.LpdacSel = LPAMP0,
					.SettleTime10us = AD5940_SettleTime10us,
					.SysClkFreq = SysClkFreq,
					.TimeOut10us = AD5940_TimeOut10us,
				};
				err = AD5940_LPDACCal(&LPDACCal, &ad5940_LPDACPara);
				printk("AD5940_LPDACCal: %d\n", err);
				printk("LPDACPara.kC2V_DAC12B: %f\n", ad5940_LPDACPara.kC2V_DAC12B);
				printk("LPDACPara.bC2V_DAC12B: %f\n", ad5940_LPDACPara.bC2V_DAC12B);
				printk("LPDACPara.kC2V_DAC6B: %f\n", ad5940_LPDACPara.kC2V_DAC6B);
				printk("LPDACPara.bC2V_DAC6B: %f\n", ad5940_LPDACPara.bC2V_DAC6B);
				printk("LPDACPara.kV2C_DAC12B: %f\n", ad5940_LPDACPara.kV2C_DAC12B);
				printk("LPDACPara.bV2C_DAC12B: %f\n", ad5940_LPDACPara.bV2C_DAC12B);
				printk("LPDACPara.kV2C_DAC6B: %f\n", ad5940_LPDACPara.kV2C_DAC6B);
				printk("LPDACPara.bV2C_DAC6B: %f\n", ad5940_LPDACPara.bV2C_DAC6B);

				if(err != AD5940ERR_OK) return err;
			}

			printk("ad5940_command_task_run: Calibration\n");
		}

		// LFOSCMeasure
		{
			LFOSCMeasure_Type LFOSCMeasure = {
				.CalDuration = 1000,
				.CalSeqAddr = 0x00000000,
				.SystemClkFreq = SysClkFreq,
			};
			err = AD5940_LFOSCMeasure(
				&LFOSCMeasure,
				&LFOSCFreq
			);

			printk("LFOSCMeasure: %f\n", LFOSCFreq);
		}

		// Config Loop
		{
			AD5940_AFECtrlS(AFECTRL_ALL, bFALSE);  /* Init all to disable state */

			AD5940_REFCfgS(&param.aferef_cfg);
			AD5940_LPLoopCfgS(&param.lploop_cfg);
			AD5940_HSLoopCfgS(&param.hsloop_cfg);
			AD5940_DSPCfgS(&param.dsp_cfg);

			/* Enable all of them. They are automatically turned off during hibernate mode to save power */
			AD5940_AFECtrlS(param.AfeCtrlSet, bTRUE);

			printk("ad5940_command_task_run: Config Loop\n");
		}

		// Config AD5940 FIFO Task
		{
			switch (param.taskFlag)
			{
			case AD5940_COMMAND_PARMA_TASK_FLAG_TEMPERATURE:
				break;
			case AD5940_COMMAND_PARMA_TASK_FLAG_CA:
			case AD5940_COMMAND_PARMA_TASK_FLAG_CV:
			case AD5940_COMMAND_PARMA_TASK_FLAG_DPV:
				atomic_store(&ad5940_fifo_task_FIFOLen, 0);
				atomic_store(&ad5940_fifo_task_result_flag, param.FIFOResultFlag);
				break;
			case AD5940_COMMAND_PARMA_TASK_FLAG_EIS:
				break;
			default:
				break;
			}

			printk("ad5940_command_task_run: Config Loop\n");
		}

		// Write SEQ
		{
			AD5940_LPDAC0WriteS(0xFFF, 0x00);
		}

		// Config GPIO
		{

		}

		// Config WUT
		{

		}

		atomic_store(&ad5940_command_task_heart.heartbeat_max, WDT_HEART_NULL);
	}

    return err;
}

// ==================================================
// AD5940 FIFO TASK

static k_tid_t ad5940_fifo_task_tid;
static struct k_thread ad5940_fifo_task_thread;
K_THREAD_STACK_DEFINE(ad5940_fifo_task_stack, 4096);

static WDT_HEART ad5940_fifo_task_heart = {
	.heartbeat_count = 0,
	.heartbeat_max = WDT_HEART_NULL,
};

int ad5940_fifo_task_wait_ad5940_intc_triggered(void)
{
	#if defined(CONFIG_VIRUS_DETECTOR)
	return ad5940_intc0_lock_wait();
	#endif
	#if defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL)
	return ad5940_intc1_lock_wait();
	#endif
}

int ad5940_fifo_task_init_impl_zephyr(void)
{
	return 0;
}

int ad5940_fifo_task_run(void)
{
    int err = 0;
	for (;;) {
        err = ad5940_fifo_task_wait_ad5940_intc_triggered();
		atomic_store(&ad5940_fifo_task_heart.heartbeat_max, 3);
		{
			uint16_t cnt = 0;
			err = AD5940_DATAFIFOISR(
				bTRUE,
				AD5940_DATAFIFOTHRESH_UNCHANGE,
				AD5940_FIFO_BUFFERSIZE,
				ad5940_FIFOBuffer,
				&cnt
			);
			ad5940_fifo_task_FIFOIndex ++;
		}

		if(ad5940_fifo_task_FIFOIndex >= atomic_load(&ad5940_fifo_task_FIFOLen))
		{
			/* Stop Wupt right now */
			AD5940_WUPTCtrl(bFALSE);
			/* There is chance this operation will fail because sequencer could put AFE back 
			to hibernate mode just after waking up.*/
			AD5940_WUPTCtrl(bFALSE);
			/* For detailed reference on the chip's shutdown procedure, see page 129 of the datasheet.*/
			AD5940_ShutDownS();
			ad5940_fifo_task_FIFOIndex = 0;
			atomic_store(&ad5940_fifo_task_FIFOLen, 0);
		}

		{
			uint8_t flag = atomic_load(&ad5940_fifo_task_result_flag);

			uint16_t packet_length = 0;

			ble_packet_buffer[0] = flag;

			// TODO
			switch (flag)
			{
			case AD5940_FIFO_TASK_RESULT_FLAG_TEMPERATURE:
			{
				// ad5940_command_task_get_access_param_lock();
				// AD5940_convert_adc_to_temperature(
				// 	ad5940_FIFOBuffer[0],
				// 	ad5940_command_param.ADCPga,
				// 	(float*) (ble_packet_buffer + 1)
				// );
				// ad5940_command_task_release_access_param_lock();
				packet_length = 1 + sizeof(float);
				break;
			}

			case AD5940_FIFO_TASK_RESULT_FLAG_LPTIA_VOLT_TO_CURRENT:
			{
				// ad5940_command_task_get_access_param_lock();
				// AD5940_convert_adc_to_current(
				// 	ad5940_FIFOBuffer[0],
				// 	ad5940_fImpPol_Type,
				// 	ad5940_command_param.ADCPga,
				// 	ad5940_command_param.ADCRefVolt,
				// 	(float*) (ble_packet_buffer + 1)
				// );
				// ad5940_command_task_release_access_param_lock();
				packet_length = 1 + sizeof(float);
				break;
			}

			case AD5940_FIFO_TASK_RESULT_FLAG_HSTIA_VOLT_TO_CURRENT:
			{
				// ad5940_command_task_get_access_param_lock();
				// AD5940_convert_adc_to_current(
				// 	ad5940_FIFOBuffer[0],
				// 	ad5940_fImpPol_Type,
				// 	ad5940_command_param.ADCPga,
				// 	ad5940_command_param.ADCRefVolt,
				// 	(float*) (ble_packet_buffer + 1)
				// );
				// ad5940_command_task_release_access_param_lock();
				packet_length = 1 + sizeof(float);
				break;
			}
			
			default:
				break;
			}

			err = BLE_SIMPLE_send_packet(
				ble_packet_buffer,
				packet_length
			);
		}
		atomic_store(&ad5940_fifo_task_heart.heartbeat_max, WDT_HEART_NULL);
	}

    return err;
}

// ==================================================
// BLE Command Receiver Task

static k_tid_t ble_command_receiver_task_tid;
static struct k_thread ble_command_receiver_task_thread;
K_THREAD_STACK_DEFINE(ble_command_receiver_task_stack, 4096);

static WDT_HEART ble_command_receiver_task_heart = {
	.heartbeat_count = 0,
	.heartbeat_max = WDT_HEART_NULL,
};

int ble_command_receiver_task_init_impl_zephyr(void)
{
	return 0;
}

#define BLE_COMMAND_RECEIVER_RESPONSE_LENGTH 3
uint8_t ble_command_receiver_response[BLE_COMMAND_RECEIVER_RESPONSE_LENGTH] = {0xFF, 0xFF, 0xFF};

#define PCAKET_PART_0 0
#define PCAKET_PART_1 150

int ble_command_receiver_task_run(void)
{
	BLE_SIMPLE_ERROR err = 0;

	for(;;)
	{
		err = BLE_SIMPLE_wait_new_packet_received();
		if(err) return err;

		atomic_store(&ble_command_receiver_task_heart.heartbeat_max, 3);

		{
			uint16_t len;
			err = BLE_SIMPLE_read_packet(
				BLE_PACKET_MAX_LENGTH,
				ble_packet_buffer,
				&len
			);
		}
		if(err) return err;

		uint8_t flag = ble_packet_buffer[0];
		uint8_t *packet = ble_packet_buffer + 1;

		uint16_t part;
		switch (flag)
		{
		case 0:
			part = PCAKET_PART_0;
			break;
		case 1:
			part = PCAKET_PART_1;
			break;
		default:
			break;
		}
		
		uint8_t *param = ((uint8_t *) &ad5940_command_param) + part;
		ad5940_command_task_get_access_param_lock();
		memcpy(param, packet, (sizeof(AD5940_COMMAND_PARMA) - part));
		ad5940_command_task_release_access_param_lock();

		if(flag == 1)
		{
			ad5940_command_task_trigger();
			printk("BLE: ad5940_command_task_trigger\n");
		}

		// Return a response to tell the host that the command has been received.
		{
			BLE_SIMPLE_send_packet(ble_command_receiver_response, BLE_COMMAND_RECEIVER_RESPONSE_LENGTH);
		}
		
		atomic_store(&ble_command_receiver_task_heart.heartbeat_max, WDT_HEART_NULL);
	}

	return err;
}

// ==================================================
// UART Receiver Task

#include "uart0.h"

#if defined(CONFIG_VIRUS_DETECTOR)

/* change this to any other UART peripheral if desired */
#define UART_DEVICE_NODE DT_CHOSEN(zephyr_shell_uart)
static const struct device *const uart_dev = DEVICE_DT_GET(UART_DEVICE_NODE);
static uint16_t uart_command_receiver_task_serial_count = 0;

/*
 * Read characters from UART until line end is detected. Afterwards push the
 * data to the message queue.
 */
static void uart_command_receiver_task_serial_cb(const struct device *dev, void *user_data)
{
	uint8_t *c = (uint8_t*) &ad5940_command_param;

	if (!uart_irq_update(dev)) {
		return;
	}

	if (!uart_irq_rx_ready(dev)) {
		return;
	}

	/* read until FIFO empty */
	while(uart_fifo_read(dev, (c + uart_command_receiver_task_serial_count), 1) == 1)
	{
		uart_command_receiver_task_serial_count++;
		if(uart_command_receiver_task_serial_count >= sizeof(ad5940_command_param))
		{
			uart_command_receiver_task_serial_count = 0;
			ad5940_command_task_trigger();
			printk("uart: ad5940_command_task_trigger\n");
		}
		printk("uart len: %u / %u\n", uart_command_receiver_task_serial_count, sizeof(ad5940_command_param));
	}
}

#endif
#if defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL)
#endif

int main(void)
{
	int err = 0;

	// Config GPIO
	{
		#if defined(CONFIG_VIRUS_DETECTOR)
		err = ad5940_intc0_lock_init_impl_zephyr();
		if (err) return err;

		err = AD5940_intc0_impl_zephyr_init(
			&ad5940_gpio0_ctx,
			&ad5940_gpio0_dt,
			ad5940_intc0_lock_boardcast_impl_zephyr
		);
		if (err) return err;
		#endif

		#if defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL)
		err = ad5940_intc1_lock_init_impl_zephyr();
		if (err) return err;
		err = AD5940_intc1_impl_zephyr_init(
			&ad5940_gpio7_ctx,
			&ad5940_gpio7_dt,
			ad5940_intc1_lock_boardcast_impl_zephyr
		);
		if (err) return err;
		#endif

		#if defined(CONFIG_VIRUS_DETECTOR)
		err = AD5940_Rst_impl_zephyr_init(&ad5940_reset_dt);
		if (err) return err;
		#endif

		err = AD5940_spi_impl_zephyr_init(
			&spi_1_cfg,
			&spi_1_done_sig,
			spi_1_device,
			&spi_1_cs
		);
		if (err) return err;
		printk("GPIO Initialize finished.\n");
	}

	// Config UART
	{
		#if defined(CONFIG_VIRUS_DETECTOR)
		err = uart0_init(uart_dev, uart_command_receiver_task_serial_cb);
		uart_command_receiver_task_serial_count = 0;
		if(err) return err;
		printk("UART Initialize finished.\n");
		#endif
		#if defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL)
		#endif
	}

	{	
		// AD5940 Init
		{
			AD5940_SEQGenInit(
				ad5940_SEQGenBuffer, 
				AD5940_SEQGEN_BUFFERSIZE
			);

			// Reset
			#if defined(CONFIG_VIRUS_DETECTOR)
			AD5940_HWReset();
			#endif
			#if defined(CONFIG_ALL_IN_ONE_JOHNNY_OVAL)
			err = AD5940_SoftRst();
			#endif
			if (err) return err;

			/* Platform configuration */
			AD5940_Initialize();
			if (err) return err;

			/* Enable AFE to enter sleep mode. */
			AD5940_SleepKeyCtrlS(SLPKEY_UNLOCK);
			if (err) return err;

			/* Goto hibernate */
			AD5940_EnterSleepS();
			if (err) return err;
		}
		printk("AD5940 Initialize finished.\n");
	}

	{
		// BLE
		err = BLE_SIMPLE_IMPL_NRF_init();
		if (err) return err;
		BLE_SIMPLE_IMPL_NRF_wait_inited();
		printk("BLE Initialize finished.\n");
	}

	{
		// ==================================================
		// AD5940 command task

		err = ad5940_command_task_init_impl_zephyr();
		if (err) return err;

		ad5940_command_task_tid = k_thread_create(
			&ad5940_command_task_thread,
			ad5940_command_task_stack,
			K_THREAD_STACK_SIZEOF(ad5940_command_task_stack),
			ad5940_command_task_run,
			NULL, NULL, NULL,
			5, 0,
			K_NO_WAIT
		);

		// ==================================================
		// AD5940 fifo task

		err = ad5940_fifo_task_init_impl_zephyr();
		if (err) return err;

		ad5940_fifo_task_tid = k_thread_create(
			&ad5940_fifo_task_thread,
			ad5940_fifo_task_stack,
			K_THREAD_STACK_SIZEOF(ad5940_fifo_task_stack),
			ad5940_fifo_task_run,
			NULL, NULL, NULL,
			5, 0,
			K_NO_WAIT
		);

		// ==================================================
		// BLE Command Receiver Task

		err = ble_command_receiver_task_init_impl_zephyr();
		if (err) return err;

		ble_command_receiver_task_tid = k_thread_create(
			&ble_command_receiver_task_thread,
			ble_command_receiver_task_stack,
			K_THREAD_STACK_SIZEOF(ble_command_receiver_task_stack),
			ble_command_receiver_task_run,
			NULL, NULL, NULL,
			5, 0,
			K_NO_WAIT
		);
		printk("Task Initialize finished.\n");
	}
	
	err = watchdog0_init();
	if (err) return err;

	{
		// Since some AD5940 FIFOs may be blocked upon first use after power-on, 
		// this operation is necessary to ensure proper functionality.
		KERNEL_SLEEP_ms(100);
		err = watchdog0_feed();
		if (err) return err;
		// AD5940_TASK_MEASUREMENT_PARAM param = {
		// 	.type = AD5940_TASK_TYPE_TEMPERATURE,
		// 	.param.temperature = {
		// 		.sampling_interval = 0.01,
		// 		.sampling_time = 0.01,
		// 		.TEMPSENS = 0,
		// 	},
		// };
		// for(size_t i=0; i<4; i++)
		// {
		// 	ad5940_command_task_measure(&param);
		// 	KERNEL_SLEEP_ms(100);
		// 	err = watchdog0_feed();
		// 	if (err) return err;
		// }
		printk("Watch Dog Initialize finished.\n");
	}

	// ==================================================
	// Watch dog timer
	
	err = watchdog0_feed();
	if (err) return err;
	
	for(;;)
	{
		err = WDT_heartbeat(&ad5940_command_task_heart);
		if(err) return err;
		err = WDT_heartbeat(&ad5940_fifo_task_heart);
		if(err) return err;
		err = WDT_heartbeat(&ble_command_receiver_task_heart);
		if(err) return err;

    	k_sleep(K_MSEC(4.5e2));
		err = watchdog0_feed();
		if(err) return err;
	}

	return 0;
}
