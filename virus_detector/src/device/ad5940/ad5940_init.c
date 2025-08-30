#include "ad5940_init.h"

#include "ad5940_hardware.h"

#include "ad5940_lock.h"

#include "ad5940_main.h"

#define AD5940_SEQ_GEN_BUFF 1000
static uint32_t ad5940_seq_gen_buff[AD5940_SEQ_GEN_BUFF];
AD5940_ClockConfig ad5940_clockConfig;
float ad5940_lfoscFrequency;

AD5940Err ad5940_init(void)
{
	AD5940Err err = AD5940ERR_OK;

	ad5940_afeintc0_lock_init();

	err = AD5940_MAIN_init(
		ad5940_seq_gen_buff,
		AD5940_SEQ_GEN_BUFF,
		AD5940_MAIN_INIT_RESET_OPTION_HARDWARE_RESET
	);
	if (err) return err;

    /* Wakeup AFE by read register, read 10 times at most */
    if(AD5940_WakeUp(10) > 1000) return AD5940ERR_WAKEUP;  /* Wakeup Failed */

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

	return err;
}
