// Curtis Electromusic Specialties CEM3394 uP-Controllable Synthesizer Voice
// based on the MAME implementation by Aaron Giles & m1macrophage

#define CEM3394_VCO_FREQUENCY		0
#define CEM3394_FINAL_GAIN			1
#define CEM3394_FILTER_RESONANCE	2
#define CEM3394_FILTER_FREQENCY		3
#define CEM3394_MIXER_BALANCE		4
#define CEM3394_MODULATION_AMOUNT	5
#define CEM3394_PULSE_WIDTH			6
#define CEM3394_WAVE_SELECT			7

// r_vco: pin 1 resistor, c_vco: pin 4 cap, c_vcf: VCF cap, c_ac: VCF output AC-coupling cap
void cem3394_init(INT32 num_chips, INT32 sample_rate, double r_vco, double c_vco, double c_vcf, double c_ac);
void cem3394_exit();
void cem3394_reset();
void cem3394_scan(INT32 nAction, INT32 *pnMin);

void cem3394_set_voltage(INT32 chip, INT32 input, double voltage);
void cem3394_set_output_gain(INT32 chip, double gain);

double cem3394_get_vco_freq(INT32 chip);	// Hz
double cem3394_get_filt_res(INT32 chip);	// 0 .. ~4 (self oscillation)
double cem3394_get_filt_freq(INT32 chip);	// Hz
double cem3394_get_final_gain(INT32 chip);	// linear 0 .. 1

// render "samples" samples (at sample_rate) of all chips, mixed into "out" (adds, scaled by "mix")
// ext is the shared external input (pin 9), may be NULL
void cem3394_render(const float *ext, float *out, INT32 samples, float mix);
