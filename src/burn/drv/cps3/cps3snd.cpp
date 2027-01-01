#include "cps3.h"

// CPS-3 sound emulation by Philip Bennett

#define CPS3_VOICES		16

#define CPS3_SND_RATE			(42954545.0 / 3 / 384)
#define CPS3_SND_CEILING		23150	// measured on hardware (issue #3014), -3.02 dB
#define CPS3_SND_MAX_LEN		2048	// samples of the chip in a frame

typedef struct {
	UINT16 regs[16];
	UINT32 pos;
	UINT16 frac;
} cps3_voice;

typedef struct {
	cps3_voice voice[CPS3_VOICES];
	UINT16 key;

	UINT8 * rombase;

	// resampling: position of the frame in the output of the chip (16.16), last samples of the previous frame
	UINT32 phase;
	INT16 carry[3][2];

	double gain[2];
	INT32 output_dir[2];

} cps3snd_chip;

static cps3snd_chip * chip;

UINT8 __fastcall cps3SndReadByte(UINT32 addr)
{
	addr &= 0x000003ff;
	bprintf(PRINT_NORMAL, _T("SND Attempt to read byte value of location %8x\n"), addr);
	return 0;
}

UINT16 __fastcall cps3SndReadWord(UINT32 addr)
{
	addr &= 0x000003ff;
	
	if (addr < 0x200)	{
		return chip->voice[addr >> 5].regs[(addr>>1) & 0xf];
	} else
	if (addr == 0x200)	{
		return chip->key;
	} else

	bprintf(PRINT_NORMAL, _T("SND Attempt to read word value of location %8x\n"), addr);
	return 0;
}

UINT32 __fastcall cps3SndReadLong(UINT32 addr)
{
	addr &= 0x000003ff;
	
	bprintf(PRINT_NORMAL, _T("SND Attempt to read long value of location %8x\n"), addr);
	return 0;
}

void __fastcall cps3SndWriteByte(UINT32 addr, UINT8 data)
{
	addr &= 0x000003ff;
	bprintf(PRINT_NORMAL, _T("SND Attempt to write byte value %2x to location %8x\n"), data, addr);
}

void __fastcall cps3SndWriteWord(UINT32 addr, UINT16 data)
{
	addr &= 0x000003ff;
	
	if (addr < 0x200) {
		chip->voice[addr >> 5].regs[(addr>>1) & 0xf] = data;
		//bprintf(PRINT_NORMAL, _T("SND Attempt to write word value %4x to Chip[%02d][%02d] %s\n"), data, addr >> 5, (addr>>2) & 7, (addr & 0x02) ? "lo" : "hi" );
	} else
	if (addr == 0x200) {
		UINT16 key = data;
		for (INT32 i = 0; i < CPS3_VOICES; i++) {
			// Key off -> Key on
			if ((key & (1 << i)) && !(chip->key & (1 << i)))	{
				chip->voice[i].frac = 0;
				chip->voice[i].pos = 0;
			}
		}
		chip->key = key;
	} else
		bprintf(PRINT_NORMAL, _T("SND Attempt to write word value %4x to location %8x\n"), data, addr);
	
}

void __fastcall cps3SndWriteLong(UINT32 addr, UINT32 data)
{
	//addr &= 0x000003ff;
	if (addr == 0x240e0210) return; // NOP (jojoba*)
	bprintf(PRINT_NORMAL, _T("SND Attempt to write long value %8x to location %8x\n"), data, addr);
}

INT32 cps3SndInit(UINT8 * sndrom)
{
	chip = (cps3snd_chip *)BurnMalloc( sizeof(cps3snd_chip) );
	if ( chip ) {
		memset( chip, 0, sizeof(cps3snd_chip) );
		chip->rombase = sndrom;
		
		/* 
		 * CPS-3 Sound chip clock: 42954545 / 3 / 384 = 37286.93
		 */
		
		chip->gain[BURN_SND_CPS3SND_ROUTE_1] = 1.00;
		chip->gain[BURN_SND_CPS3SND_ROUTE_2] = 1.00;
		chip->output_dir[BURN_SND_CPS3SND_ROUTE_1] = BURN_SND_ROUTE_LEFT;
		chip->output_dir[BURN_SND_CPS3SND_ROUTE_2] = BURN_SND_ROUTE_RIGHT;
		
		return 0;
	}
	return 1;
}

void cps3SndSetRoute(INT32 nIndex, double nVolume, INT32 nRouteDir)
{
	chip->gain[nIndex] = nVolume;
	chip->output_dir[nIndex] = nRouteDir;
}

void cps3SndReset()
{
	memset(chip->voice, 0, sizeof(chip->voice));
	memset(chip->carry, 0, sizeof(chip->carry));
	chip->key = 0;
	chip->phase = 0;
}

void cps3SndExit()
{
	BurnFree( chip );
}

static INT32 cps3_snd_clip(INT32 sample)
{
	if (sample > CPS3_SND_CEILING) return CPS3_SND_CEILING;
	if (sample < -CPS3_SND_CEILING) return -CPS3_SND_CEILING;
	return sample;
}

// output of the chip, at its own rate
static void cps3_snd_render(INT32 (*mix)[2], INT32 samples)
{
	INT8 * base = (INT8 *)chip->rombase;
	cps3_voice *vptr = &chip->voice[0];

	memset(mix, 0, samples * sizeof(mix[0]));

	for (INT32 i = 0; i < CPS3_VOICES; i++, vptr++) {
		if (~chip->key & (1 << i)) continue;

		UINT32 start	= ((vptr->regs[ 3] << 16) | vptr->regs[ 2]) - 0x400000;
		UINT32 loop_end	= ((vptr->regs[11] << 16) | vptr->regs[10]) - 0x400000;
		UINT32 end		= ((vptr->regs[13] << 16) | vptr->regs[12]) - 0x400000;
		UINT32 loop		= ((vptr->regs[ 9] << 16) | vptr->regs[ 7]) - 0x400000;
		UINT32 step		= vptr->regs[6] + 1;
		INT32 looping	= vptr->regs[5];

		INT32 vol_l = (INT16)vptr->regs[15];
		INT32 vol_r = (INT16)vptr->regs[14];

		if (looping) end = loop_end;

		UINT32 pos = vptr->pos;
		UINT32 frac = vptr->frac;

		for (INT32 j = 0; j < samples; j++) {
			if (start + pos >= end) {
				// don't force key off [hap 5/31/14]
				if (!looping) break;

				if (loop < end) pos -= ((start + pos - end) / (end - loop) + 1) * (end - loop);
				else pos = loop - start;
			}

			UINT32 next = start + pos + 1;
			if (next >= end) next = looping ? loop : end - 1;

			// 8bit sample store with 16bit bigend ???
			INT32 sample = base[(start + pos) ^ 1] * (INT32)(0x1000 - frac) + base[next ^ 1] * (INT32)frac;

			mix[j][0] += ((sample >> 4) * vol_l) >> 16;
			mix[j][1] += ((sample >> 4) * vol_r) >> 16;

			frac += step;
			pos += frac >> 12;
			frac &= 0xfff;
		}

		vptr->pos = pos;
		vptr->frac = frac;
	}
}

void cps3SndUpdate()
{
	static INT32 mix[CPS3_SND_MAX_LEN][2];
	static INT16 native[CPS3_SND_MAX_LEN + 3][2];

	UINT32 frame = (UINT32)(CPS3_SND_RATE * 100.0 / nBurnFPS * 65536.0 + 0.5);
	UINT32 phase = chip->phase;
	INT32 samples = (phase + frame) >> 16;
	if (samples > CPS3_SND_MAX_LEN) samples = CPS3_SND_MAX_LEN;

	cps3_snd_render(mix, samples);

	memcpy(native, chip->carry, sizeof(chip->carry));
	for (INT32 i = 0; i < samples; i++) {
		native[i + 3][0] = cps3_snd_clip(mix[i][0]);
		native[i + 3][1] = cps3_snd_clip(mix[i][1]);
	}
	memcpy(chip->carry, native + samples, sizeof(chip->carry));
	chip->phase = (phase + frame) & 0xffff;

	if (!pBurnSoundOut || nBurnSoundLen <= 0) return;

	INT16 *buffer = pBurnSoundOut;

	for (INT32 i = 0; i < nBurnSoundLen; i++, buffer += 2) {
		UINT32 at = phase + (UINT32)(((UINT64)frame * i) / nBurnSoundLen);
		INT32 index = at >> 16;
		INT32 weight = (at >> 4) & 0xfff;
		INT32 left = 0, right = 0;

		for (INT32 route = 0; route < 2; route++) {
			INT32 sample = INTERPOLATE4PS_16BIT(weight, native[index][route], native[index + 1][route], native[index + 2][route], native[index + 3][route]);
			sample = (INT32)(cps3_snd_clip(sample) * chip->gain[route]);

			if (chip->output_dir[route] & BURN_SND_ROUTE_LEFT) left += sample;
			if (chip->output_dir[route] & BURN_SND_ROUTE_RIGHT) right += sample;
		}

		buffer[0] = BURN_SND_CLIP(right);
		buffer[1] = BURN_SND_CLIP(left);
	}
}

INT32 cps3SndScan(INT32 nAction)
{
	if (nAction & ACB_DRIVER_DATA) {
		
		SCAN_VAR( chip->voice );
		SCAN_VAR( chip->key );
		SCAN_VAR( chip->phase );
		SCAN_VAR( chip->carry );
		
	}
	return 0;
}

