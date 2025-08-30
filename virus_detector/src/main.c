/*
 * Copyright (c) 2018 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/** @file
 *  @brief Nordic UART Bridge Service (NUS) sample
 */

#include <zephyr/types.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <soc.h>

#include <stdio.h>

#include <zephyr/logging/log.h>
#define LOG_MODULE_NAME main
static LOG_MODULE_REGISTER(LOG_MODULE_NAME);

#include "ble_simple_impl_zephyr.h"

#include "ad5940_lock.h"

#include "ad5940_port_intc0_impl_zephyr.h"
#include "ad5940_port_intc1_impl_zephyr.h"
#include "ad5940_port_reset_impl_zephyr.h"
#include "ad5940_port_spi_impl_zephyr.h"

#include "ad5940_init.h"

#include "kernel_sleep.h"

#include "fan.h"
#include "fan_init.h"
#include "pump.h"
#include "pump_init.h"
#include "solenoid_valve.h"
#include "solenoid_valve_init.h"

#define MAIN_AD5940_LPTIARTIA LPTIARTIA_10K

#if defined(CONFIG_UART_CONSOLE)
#include "uart.h"
#endif

#include <zephyr/kernel.h>

#define BLE_LEN_MAX 255

#define DPV_LEN_MAX 240
static uint16_t dpv_len = 0;
uint8_t ble_packet[BLE_LEN_MAX];
uint32_t buffer[BLE_LEN_MAX / 4];
uint16_t _;

#include "ad5940_electrochemical_dpv_function.h"
#include "utl_ad5940_temperature_parameters.h"
#include "utl_ad5940_electrochemical_parameters.h"
#include "ad5940_hardware.h"

#include "ad5940_lock.h"
#include "ad5940_irq_handler.h"

#include <zephyr/drivers/gpio.h>

int ad5940_adc_send(void)
{
	int err = 0;

	uint16_t buffer_length = 0;
	err = AD5940_irq_handler(
		(dpv_len < DPV_LEN_MAX) ? -1 : 0,
		BLE_LEN_MAX,
		buffer, 
		&buffer_length
	);
	printk("AD5940_irq_handler err = %d\n", err);
	if (err) return err;
	printk("AD5940_irq_handler buffer_length = %d\n", buffer_length);
	if (buffer_length == 0)	return 0;
	for(uint16_t i = 0; i < buffer_length; i++)
	{
		fImpPol_Type calibration_result = {
			.Magnitude = 1000.0f,
			.Phase = 0.0f,
		};
		float current;
		err = AD5940_convert_adc_to_current(
			buffer[i],
			&calibration_result,
			UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_ADCPga,
			UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_ADCRefVolt,
			&current
		);
		printk("AD5940_convert_adc_to_current err = %d\n", err);

		// LOG_INF("AD5940_convert_adc_to_current index = %d, current = %f\n", dpv_len, *((float*)(ble_packet + i)));
		{
			int64_t current_nano = current * 1e9; // Convert to nanoampere
			LOG_INF("AD5940_convert_adc_to_current index = %d, current = %lld\n", dpv_len, current_nano);
		}

		memcpy(ble_packet, &dpv_len, sizeof(uint16_t));
		memcpy(ble_packet + sizeof(uint16_t), &current, sizeof(float));

		if(BLE_SIMPLE_is_connected())
		{
			BLE_SIMPLE_send_packet(
				ble_packet,
				sizeof(uint16_t) + sizeof(float)
			);
			printk("BLE_SIMPLE is connected\n");
		}
		else
		{
			printk("BLE_SIMPLE is not connected\n");
		}
		dpv_len++;
		if(dpv_len >= DPV_LEN_MAX)
		{
			err = AD5940_irq_handler(
				0,
				BLE_LEN_MAX,
				buffer, 
				&buffer_length
			);
		}
		if(err) return err;
	}
	return err;
}

static k_tid_t ad5940_adc_sender_tid;
static struct k_thread ad5940_adc_sender_thread;
K_THREAD_STACK_DEFINE(ad5940_adc_sender_stack, 4096);
int AD5940_ADC_SENDER_run(void)
{
	// BLE_SIMPLE_IMPL_NRF_wait_inited();
	AD5940Err err = 0;
	printk("AD5940_ADC_SENDER_run get ready.\n");
	for(;;)
	{
		ad5940_afeintc0_lock_wait();
    	AD5940_INTCClrFlag(AFEINTSRC_DATAFIFOTHRESH);
		printk("ad5940_afeintc0_lock_wait\n");
		err = ad5940_adc_send();
		printk("ad5940_adc_send err = %d\n", err);
		if (err) continue;
	}
}

// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%

typedef struct
{
    AD5940_ClockConfig clockConfig;
    float lfoscFrequency;

    /**
     * Refer to pages 50 and 52 of the datasheet.
     * @ref HSTIARTIA_Const
     */
    uint32_t HstiaRtiaSel;

    uint32_t SamplePeriod;
    
    float ADCRefVolt;
    int32_t SettleTime10us;
    int32_t TimeOut10us;
    
    uint32_t ADCSinc2Osr;
    uint32_t ADCSinc3Osr;

    uint32_t ADCPga;
    uint32_t PGACalType;
    float VRef1p11;
    float VRef1p82;
    
    uint32_t DftNum;
    uint32_t DftSrc;

    BoolFlag bWithCtia;
    BoolFlag HanWinEn;
    
    BoolFlag DiodeClose;

    uint32_t HstiaCtia;
    uint32_t HstiaDeRload;
    uint32_t HstiaDeRtia;

    uint32_t LpAmpPwrMod;
    uint32_t LpAmpSel;
    uint32_t LpTiaRtia;
    
} AD5940_ELECTROCHEMICAL_CALIBRATION_PARAMETERS;

typedef struct
{
    fImpPol_Type lprtia_calibration_result;
    fImpPol_Type hsrtia_calibration_result;
    LPDACPara_Type lpdac_calibration_result;
	float CalibrationFrequency;
} AD5940_ELECTROCHEMICAL_CALIBRATION_RESULTS;

static AD5940_ELECTROCHEMICAL_CALIBRATION_PARAMETERS ad5940_electrochemical_calibration_parameters = {
	.HstiaRtiaSel = 0,
	.LpTiaRtia = MAIN_AD5940_LPTIARTIA,

	// UTL parameters
	.ADCRefVolt = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_ADCRefVolt,
	.SettleTime10us = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_SettleTime10us,
	.TimeOut10us = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_TimeOut10us,
	.ADCPga = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_ADCPga,
	.PGACalType = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_PGACalType,
	.VRef1p11 = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_VRef1p11,
	.VRef1p82 = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_VRef1p82,
	.ADCSinc2Osr = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_ADCSinc2Osr,
	.ADCSinc3Osr = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_ADCSinc3Osr,
	.DftNum = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_DftNum,
	.DftSrc = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_DftSrc,
	.HanWinEn = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_HanWinEn,
	.DiodeClose = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_DiodeClose,
	.HstiaCtia = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_HstiaCtia,
	.HstiaDeRload = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_HstiaDeRload,
	.HstiaDeRtia = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_HstiaDeRtia,
	.LpAmpPwrMod = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_LpAmpPwrMod,
	.LpAmpSel = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_LpAmpSel,
	.bWithCtia = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_bWithCtia,
};

static AD5940_ELECTROCHEMICAL_CALIBRATION_RESULTS ad5940_electrochemical_calibration_results = {
};

// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%

static k_tid_t virus_detector_tid;
static struct k_thread virus_detector_thread;
K_THREAD_STACK_DEFINE(virus_detector_stack, 4096);
int virus_detector_run(void)
{
	AD5940Err err = 0;

	// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
	// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%

	/**
	 * Refer to page 55 of the datasheet.
	 * High power mode is only necessary for impedance measurements when the frequency exceeds 80 kHz.
	 */
	{
		// set Active power
		err = AD5940_set_active_power(
			AFEPWR_LP,
			0x00,
			&ad5940_clockConfig
		);
		if(err) return err;

		// cal LFOSC
		LFOSCMeasure_Type lfosc_measure = {
			.CalDuration = 1000,
			.CalSeqAddr = 0x00000000,
			.SystemClkFreq = ad5940_clockConfig.SysClkFreq,
		};
		err = AD5940_LFOSCMeasure(
			&lfosc_measure,
			&ad5940_lfoscFrequency
		);
		if(err) return err;
	}
	ad5940_electrochemical_calibration_parameters.clockConfig = ad5940_clockConfig;
	ad5940_electrochemical_calibration_parameters.lfoscFrequency = ad5940_lfoscFrequency;

	// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
	// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%

	// KERNEL_SLEEP_s(5);
	// BLE_SIMPLE_IMPL_NRF_wait_inited();
	BLE_SIMPLE_wait_connected();
	BLE_SIMPLE_wait_new_packet_received();

	// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
	// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%

    if(AD5940_WakeUp(10) > 10) return AD5940ERR_WAKEUP;  /* Wakeup Failed */

	AD5940_HPModeEn(bFALSE);

	err = AD5940_get_calibration_frequency(
		ad5940_electrochemical_calibration_parameters.clockConfig.AdcClkFreq,
		ad5940_electrochemical_calibration_parameters.SamplePeriod,
		ad5940_electrochemical_calibration_parameters.DftNum,
		ad5940_electrochemical_calibration_parameters.ADCSinc2Osr,
		ad5940_electrochemical_calibration_parameters.ADCSinc3Osr,
		&ad5940_electrochemical_calibration_results.CalibrationFrequency
	);
	if(err) return err;

	// cal ADC PGA
	{
		ADCPGACal_Type ADCPGACal;
		ADCPGACal = (ADCPGACal_Type) {
			.AdcClkFreq = ad5940_electrochemical_calibration_parameters.clockConfig.AdcClkFreq,
			.ADCPga = ad5940_electrochemical_calibration_parameters.ADCPga,
			.ADCSinc2Osr = ad5940_electrochemical_calibration_parameters.ADCSinc2Osr,
			.ADCSinc3Osr = ad5940_electrochemical_calibration_parameters.ADCSinc3Osr,
			.PGACalType = ad5940_electrochemical_calibration_parameters.PGACalType,
			.SysClkFreq = ad5940_electrochemical_calibration_parameters.clockConfig.SysClkFreq,
			.TimeOut10us = ad5940_electrochemical_calibration_parameters.TimeOut10us,
			.VRef1p11 = ad5940_electrochemical_calibration_parameters.VRef1p11,
			.VRef1p82 = ad5940_electrochemical_calibration_parameters.VRef1p82,
		};
		err = AD5940_ADCPGACal(&ADCPGACal);
		if(err) return err;
	}

	// cal LPTIA
	{
		LPTIAOffsetCal_Type LPTIAOffsetCal;
		LPTIAOffsetCal = (LPTIAOffsetCal_Type) {
			.AdcClkFreq = ad5940_electrochemical_calibration_parameters.clockConfig.AdcClkFreq,
			.ADCPga = ad5940_electrochemical_calibration_parameters.ADCPga,
			.ADCSinc2Osr = ad5940_electrochemical_calibration_parameters.ADCSinc2Osr,
			.ADCSinc3Osr = ad5940_electrochemical_calibration_parameters.ADCSinc3Osr,
			.DacData12Bit = 0,
			.DacData6Bit = 0,
			.LpAmpPwrMod = ad5940_electrochemical_calibration_parameters.LpAmpPwrMod,
			.LpAmpSel = ad5940_electrochemical_calibration_parameters.LpAmpSel,
			.LpDacVzeroMux = LPDACVZERO_12BIT,
			.LpTiaRtia = ad5940_electrochemical_calibration_parameters.LpTiaRtia,
			// .LpTiaSW = LPTIASW(5) | LPTIASW(9),
			.LpTiaSW = 0,
			.SettleTime10us = ad5940_electrochemical_calibration_parameters.SettleTime10us,
			.SysClkFreq = ad5940_electrochemical_calibration_parameters.clockConfig.SysClkFreq,
			.TimeOut10us = ad5940_electrochemical_calibration_parameters.TimeOut10us,
		};
		err = AD5940_LPTIAOffsetCal(&LPTIAOffsetCal);
		if(err) return err;
	}

	{
		LPRTIACal_Type LPRTIACal;
		LPRTIACal = (LPRTIACal_Type) {
			.AdcClkFreq = ad5940_electrochemical_calibration_parameters.clockConfig.AdcClkFreq,
			.ADCSinc2Osr = ad5940_electrochemical_calibration_parameters.ADCSinc2Osr,
			.ADCSinc3Osr = ad5940_electrochemical_calibration_parameters.ADCSinc3Osr,
			.bPolarResult = bTRUE,
			.bWithCtia = ad5940_electrochemical_calibration_parameters.bWithCtia,
			.DftCfg = {
				.DftNum = ad5940_electrochemical_calibration_parameters.DftNum,
				.DftSrc = ad5940_electrochemical_calibration_parameters.DftSrc,
				.HanWinEn = ad5940_electrochemical_calibration_parameters.HanWinEn,
			},
			.fFreq = ad5940_electrochemical_calibration_results.CalibrationFrequency,
			.fRcal = AD5940_EXTERNAL_fRcal,
			.LpAmpPwrMod = ad5940_electrochemical_calibration_parameters.LpAmpPwrMod,
			.LpAmpSel = ad5940_electrochemical_calibration_parameters.LpAmpSel,
			.LpTiaRtia = ad5940_electrochemical_calibration_parameters.LpTiaRtia,
			.SysClkFreq = ad5940_electrochemical_calibration_parameters.clockConfig.SysClkFreq,
		};
		err = AD5940_LPRtiaCal(
			&LPRTIACal, 
			&ad5940_electrochemical_calibration_results.lprtia_calibration_result
		);
		if(err) return err;
	}

	{
		LPDACCal_Type LPDACCal;
		LPDACCal = (LPDACCal_Type) {
			.LpdacSel = LPAMP0,
			.ADCRefVolt = ad5940_electrochemical_calibration_parameters.ADCRefVolt,
			.SettleTime10us = ad5940_electrochemical_calibration_parameters.SettleTime10us,
			.TimeOut10us = ad5940_electrochemical_calibration_parameters.TimeOut10us,
			.AdcClkFreq = ad5940_electrochemical_calibration_parameters.clockConfig.AdcClkFreq,
			.SysClkFreq = ad5940_electrochemical_calibration_parameters.clockConfig.SysClkFreq,
			.ADCSinc2Osr = ad5940_electrochemical_calibration_parameters.ADCSinc2Osr,
			.ADCSinc3Osr = ad5940_electrochemical_calibration_parameters.ADCSinc3Osr,
		};
		err = AD5940_LPDACCal(&LPDACCal, &ad5940_electrochemical_calibration_results.lpdac_calibration_result);
		if(err != AD5940ERR_OK) return err;
		LOG_INF("kC2V_DAC12B = %f\n", ad5940_electrochemical_calibration_results.lpdac_calibration_result.kC2V_DAC12B);
		LOG_INF("bC2V_DAC12B = %f\n", ad5940_electrochemical_calibration_results.lpdac_calibration_result.bC2V_DAC12B);
		LOG_INF("kC2V_DAC6B = %f\n", ad5940_electrochemical_calibration_results.lpdac_calibration_result.kC2V_DAC6B);
		LOG_INF("bC2V_DAC6B = %f\n", ad5940_electrochemical_calibration_results.lpdac_calibration_result.bC2V_DAC6B);
		LOG_INF("kV2C_DAC12B = %f\n", ad5940_electrochemical_calibration_results.lpdac_calibration_result.kV2C_DAC12B);
		LOG_INF("bV2C_DAC12B = %f\n", ad5940_electrochemical_calibration_results.lpdac_calibration_result.bV2C_DAC12B);
		LOG_INF("kV2C_DAC6B = %f\n", ad5940_electrochemical_calibration_results.lpdac_calibration_result.kV2C_DAC6B);
		LOG_INF("bV2C_DAC6B = %f\n", ad5940_electrochemical_calibration_results.lpdac_calibration_result.bV2C_DAC6B);
	}

	// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
	// %%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%

	AD5940_ELECTROCHEMICAL_DPV_PARAMETERS dpv_parameters = {
		.e_begin = -0.6f,
		.e_end = 0.6f,
		.e_step = 0.01f,
		.e_pulse = 0.05f,
		.t_pulse = 0.05f,
		.scan_rate = 0.05f,
		.inversion_option = AD5940_ELECTROCHEMICAL_DPV_INVERSION_OPTION_INVERT_NONE,
	};
	AD5940_ELECTROCHEMICAL_RUN_CONFIG AD5940_ELECTROCHEMICAL_RUN_CONFIG_DEFAULT = {
		.agpio_cfg = &AD5940_EXTERNAL_agpio_cfg,
		.clock_cfg = &ad5940_clockConfig,
		.LFOSCClkFreq = ad5940_lfoscFrequency,
		.DataType = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_DataType,
		.FifoSrc = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_FifoSrc,
		.FifoThresh = 1,
		.FIFOSize = FIFOSIZE_2KB,
		.SeqMemSize = SEQMEMSIZE_4KB,
	};
	
	AD5940_ELECTROCHEMICAL_AFERefCfg_Type AFERefCfg_Type =  {
	};

	AD5940_ELECTROCHEMICAL_LPDACfg_Type LPPACfg_Type = {
		.LpAmpPwrMod = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_LpAmpPwrMod,
		// .potential_cal_bias = 0.0f,
		// .potential_cal_factor = 1.0f,
		// .potential_cal_bias = -0.00009865557917579,
		// .potential_cal_factor = 1.001500656794192,
		// .potential_cal_bias = -0.00695,
		// .potential_cal_factor = 0.8776752998999711,
		// .potential_cal_bias = -0.02495,
		// .potential_cal_factor = 0.8493631934515849,
		// .potential_cal_bias = 0.0,
		// .potential_cal_factor = 1.0,
		.potential_cal_bias = 0.0,
		.potential_cal_factor = 0.8571428571428571,
	};

	AD5940_ELECTROCHEMICAL_LPTIACfg_Type LPTIACfg_Type = {
		.LpTiaRf = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_LpTiaRf,
		.LpTiaRload = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_LpTiaRload,
		.LpTiaRtia = MAIN_AD5940_LPTIARTIA,
	};

	AD5940_ELECTROCHEMICAL_DSPCfg_Type DSPCfg_Type = {
		.ADCDigCompCfg = {0},
		.ADCFilterCfg = {
			.ADCAvgNum = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_ADCAvgNum,
			.ADCRate = ad5940_clockConfig.ADCRate,
			.ADCSinc2Osr = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_ADCSinc2Osr,
			.ADCSinc3Osr = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_ADCSinc3Osr,
			.BpNotch = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_BpNotch,
			.BpSinc3 = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_BpSinc3,
			// .DFTClkEnable
			// .Sinc2NotchClkEnable,
			.Sinc2NotchEnable = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_Sinc2NotchEnable,
			// .Sinc3ClkEnable
		},
		.ADCPga = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_ADCPga,
		.DftCfg = {
			.DftNum = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_DftNum,
			.DftSrc = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_DftSrc,
			.HanWinEn = UTL_AD5940_ELECTROCHEMICAL_PARAMETERS_HanWinEn,
		},
		.StatCfg = {0},
	};

	AD5940_ELECTROCHEMICAL_LPDAC_TO_LPTIA_CONFIG lpdac_to_lptia_config = {
		.afe_ref_cfg = &AFERefCfg_Type,
		.dsp_cfg = &DSPCfg_Type,
		.lpdac_cfg = &LPPACfg_Type,
		.lptia_cfg = &LPTIACfg_Type,
	};
	AD5940_ELECTROCHEMICAL_DPV_CONFIG dpv_config = {
		.parameters = &dpv_parameters,
		.run_cfg = &AD5940_ELECTROCHEMICAL_RUN_CONFIG_DEFAULT,
		.path_type = 0, // lpdac_to_lptia
		.path.lpdac_to_lptia = &lpdac_to_lptia_config,
	};
	for(;;) {
		// Solenoid_Valve_toggle();
		// Pump_toggle();
		// Fan_toggle();
		// printk("Solenoid Valve, Pump, Fan On.\n");

		// KERNEL_SLEEP_m(2);

		// Solenoid_Valve_toggle();
		// Fan_toggle();
		// printk("Solenoid Valve, Fan Off.\n");

		// KERNEL_SLEEP_m(2);

		// Pump_toggle();
		// printk("Pump Off.\n");








		// Fan_toggle();
		// printk("Fan On.\n");
		// KERNEL_SLEEP_s(20);
		// Fan_toggle();
		// printk("Fan Off.\n");
		// KERNEL_SLEEP_s(1);

		// Pump_toggle();
		// printk("Pump On.\n");
		// KERNEL_SLEEP_s(20);
		// Pump_toggle();
		// printk("Pump Off.\n");
		// KERNEL_SLEEP_s(1);

		// Solenoid_Valve_toggle();
		// printk("Solenoid Valve On.\n");
		// KERNEL_SLEEP_s(20);
		// Solenoid_Valve_toggle();
		// printk("Solenoid Valve Off.\n");
		// KERNEL_SLEEP_s(1);




		Fan_toggle();
		KERNEL_SLEEP_s(10);
		Pump_toggle();
		KERNEL_SLEEP_s(10);
		Solenoid_Valve_toggle();
		KERNEL_SLEEP_s(10);
		Solenoid_Valve_toggle();
		KERNEL_SLEEP_s(10);
		Pump_toggle();
		KERNEL_SLEEP_s(10);
		Fan_toggle();
		KERNEL_SLEEP_s(1);



		
		for(size_t j = 0; j < 3; j++)
		{
			err = AD5940_ELECTROCHEMICAL_DPV_start(&dpv_config);
			printk("AD5940_ELECTROCHEMICAL_DPV_start err = %d\n", err);
			if (err) continue;
			{
				KERNEL_SLEEP_ms(10);
				for(; dpv_len < DPV_LEN_MAX;)
				{
					KERNEL_SLEEP_ms(dpv_parameters.t_pulse * 1000);
					err = ad5940_adc_send();
					printk("ad5940_adc_send step err = %d\n", err);
					if (err) continue;

					KERNEL_SLEEP_ms(((dpv_parameters.e_step / dpv_parameters.scan_rate) - dpv_parameters.t_pulse) * 1000);
					err = ad5940_adc_send();
					printk("ad5940_adc_send pulse err = %d\n", err);
					if (err) continue;
				}
				// Reset the buffer
				dpv_len = 0;
				printk("AD5940_ELECTROCHEMICAL_DPV_start finished.\n");
			}
			KERNEL_SLEEP_m(1);
		}
		KERNEL_SLEEP_m(2);
	}
}

int main(void)
{
	int err = 0;

	// if ((NRF_UICR->REGOUT0 & UICR_REGOUT0_VOUT_Msk) 
	// 	!= (UICR_REGOUT0_VOUT_3V0 << UICR_REGOUT0_VOUT_Pos)) {
	// 	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Wen << NVMC_CONFIG_WEN_Pos;
	// 	while (NRF_NVMC->READY == NVMC_READY_READY_Busy);
	// 	NRF_UICR->REGOUT0 = (NRF_UICR->REGOUT0 & ~((uint32_t)UICR_REGOUT0_VOUT_Msk))
	// 					| (UICR_REGOUT0_VOUT_3V0 << UICR_REGOUT0_VOUT_Pos);
	// 	NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren << NVMC_CONFIG_WEN_Pos;
	// 	while (NRF_NVMC->READY == NVMC_READY_READY_Busy);
	// 	NVIC_SystemReset(); // 重啟讓設定位生效
	// }

	ad5940_afeintc0_lock_init();

	err = AD5940_intc0_impl_zephyr_init();
	if (err) return err;
	err = AD5940_intc1_impl_zephyr_init();
	if (err) return err;
	err = AD5940_Rst_impl_zephyr_init();
	if (err) return err;
	err = AD5940_spi_impl_zephyr_init();
	if (err) return err;

	#if defined(CONFIG_UART_CONSOLE)
	err = uart_init();
	if(err) return err;
	printk("UART Initialize finished.\n");
	#endif

	err = ad5940_init();
	printk("ad5940_init err = %d\n", err);
	if(err) return err;

	err = BLE_SIMPLE_IMPL_NRF_init();
	if(err) return err;

	err = Fan_init();
	if(err) return err;

	err = Pump_init();
	if(err) return err;

	err = Solenoid_Valve_init();
	if(err) return err;
	printk("Pins Initialize finished.\n");

	// ad5940_adc_sender_tid = k_thread_create(
	// 	&ad5940_adc_sender_thread,
	// 	ad5940_adc_sender_stack,
	// 	K_THREAD_STACK_SIZEOF(ad5940_adc_sender_stack),
	// 	AD5940_ADC_SENDER_run,
	// 	NULL, NULL, NULL,
	// 	5, 0,
	// 	K_NO_WAIT
	// );
	// printk("ad5940_adc_sender_thread Initialize finished.\n");

	virus_detector_tid = k_thread_create(
		&virus_detector_thread,
		virus_detector_stack,
		K_THREAD_STACK_SIZEOF(virus_detector_stack),
		virus_detector_run,
		NULL, NULL, NULL,
		5, 0,
		K_NO_WAIT
	);
	printk("virus_detector_thread Initialize finished.\n");

	printk("All Initialize finished.\n");
	
	return 0;
}
