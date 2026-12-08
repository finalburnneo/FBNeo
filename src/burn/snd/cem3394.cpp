// Curtis Electromusic Specialties CEM3394 uP-Controllable Synthesizer Voice
// based on the MAME implementation by Aaron Giles & m1macrophage

#include "burnint.h"
#include "cem3394.h"
#include <math.h>

#define MAX_CEM		8

// use 0.25 as the base volume for pulses
static const double PULSE_VOLUME    = 0.25;
static const double SAWTOOTH_VOLUME = PULSE_VOLUME * 1.27;
static const double TRIANGLE_VOLUME = SAWTOOTH_VOLUME * 1.27;
static const double EXTERNAL_VOLUME = PULSE_VOLUME;

struct cem_voice {
	// raw control voltages
	double cv[8];

	// derived parameters
	INT32 tri, saw;
	double vco_frequency;
	double pulse_width;
	double volume;
	double mixer_internal;
	double mixer_external;
	double filter_frequency;
	double filter_modulation;
	double filter_resonance;
	double output_gain;

	// vco
	float phase;
	float step;

	// vcf
	float fc_last;
	float alpha[4], beta[4], state[4];
	float alpha0, G4, gain_comp_scale;

	// ac coupling
	float hp_lp;

	UINT32 rng;
};

static cem_voice chips[MAX_CEM];
static INT32 num_cem = 0;
static INT32 cem_rate = 96000;
static double vco_zero_freq;
static double filter_zero_freq;
static float hp_alpha;

static double compute_db(double voltage)
{
	if (voltage >= 4.0) return 0.0;
	if (voltage <= 0.0) return 90.0;
	if (voltage >= 2.5) return (4.0 - voltage) * (1.0 / 1.5) * 20.0;

	double temp = 20.0 * pow(2.0, 2.5 - voltage);
	return (temp > 90.0) ? 90.0 : temp;
}

static double compute_db_volume(double voltage)
{
	return pow(0.891251, compute_db(voltage));
}

static void recalc_res(cem_voice *v)
{
	const float res = (float)v->filter_resonance;
	v->alpha0 = 1.0f / (1.0f + res * v->G4);
	v->gain_comp_scale = 1.0f + 0.2f * res; // configure_bass_gain_comp(0.2)
}

static void recalc_filter(cem_voice *v, float fc)
{
	const float T = 1.0f / (float)cem_rate;
	const float w = 2.0f * (float)M_PI * fc;
	const float wmax = 2.0f * (float)M_PI * ((0.75f * cem_rate / 2.0f < 16000.0f) ? (0.75f * cem_rate / 2.0f) : 16000.0f);

	float g;
	if (w <= wmax)
		g = tanf(w * T / 2.0f);
	else
		g = tanf(wmax * T / 2.0f) / wmax * w;

	const float gp1 = 1.0f + g;
	const float a = g / gp1;

	for (INT32 i = 0; i < 4; i++) v->alpha[i] = a;

	v->beta[0] = (a * a * a) / gp1;
	v->beta[1] = (a * a) / gp1;
	v->beta[2] = a / gp1;
	v->beta[3] = 1.0f / gp1;
	v->G4 = a * a * a * a;

	v->fc_last = fc;
	recalc_res(v);
}

void cem3394_set_voltage(INT32 chip, INT32 input, double cv)
{
	cem_voice *v = &chips[chip];

	if (cv == v->cv[input]) return;
	v->cv[input] = cv;

	switch (input)
	{
		case CEM3394_VCO_FREQUENCY:
			// frequency varies from -4.0 to +4.0, at 0.75V/octave
			v->vco_frequency = vco_zero_freq * pow(2.0, -cv * (1.0 / 0.75));
			v->step = (float)(v->vco_frequency / cem_rate);
			if (v->step > 0.5f) v->step = 0.5f;
		break;

		case CEM3394_MODULATION_AMOUNT:
			if (cv < 0.01)
				v->filter_modulation = 0;
			else if (cv > 3.5)
				v->filter_modulation = 1.98;
			else
				v->filter_modulation = 1.98 * (cv - 0.01) / (3.5 - 0.01);
		break;

		case CEM3394_WAVE_SELECT:
			v->tri = (cv >= -0.5 && cv < 1.9);
			v->saw = (cv >= 0.35);
		break;

		case CEM3394_PULSE_WIDTH:
			v->pulse_width = 0.5 * cv;
			if (v->pulse_width < 0.0) v->pulse_width = 0.0;
			if (v->pulse_width > 1.0) v->pulse_width = 1.0;
		break;

		case CEM3394_MIXER_BALANCE:
			if (cv >= 0.0) {
				v->mixer_internal = compute_db_volume(3.55 - cv);
				v->mixer_external = compute_db_volume(3.55 + 0.45 * (cv * 0.25));
			} else {
				v->mixer_internal = compute_db_volume(3.55 - 0.45 * (cv * 0.25));
				v->mixer_external = compute_db_volume(3.55 + cv);
			}
		break;

		case CEM3394_FILTER_RESONANCE:
			v->filter_resonance = (cv < 0.0) ? 0.0 : (4.0 * cv / 2.5);
			recalc_res(v);
		break;

		case CEM3394_FILTER_FREQENCY:
			// filter frequency varies from -3.0 to +4.0, at 0.375V/octave
			v->filter_frequency = filter_zero_freq * pow(2.0, -cv * (1.0 / 0.375));
		break;

		case CEM3394_FINAL_GAIN:
			v->volume = compute_db_volume(cv);
		break;
	}
}

void cem3394_set_output_gain(INT32 chip, double gain)
{
	chips[chip].output_gain = gain;
}

double cem3394_get_vco_freq(INT32 chip)   { return chips[chip].vco_frequency; }
double cem3394_get_filt_res(INT32 chip)   { return chips[chip].filter_resonance; }
double cem3394_get_filt_freq(INT32 chip)  { return chips[chip].filter_frequency; }
double cem3394_get_final_gain(INT32 chip) { return chips[chip].volume; }

static inline float poly_blep(float t, float dt)
{
	if (t < dt) {
		t /= dt;
		return t + t - t * t - 1.0f;
	} else if (t > 1.0f - dt) {
		t = (t - 1.0f) / dt;
		return t * t + t + t + 1.0f;
	}
	return 0.0f;
}

static inline float fpmod1(float x)
{
	return x - floorf(x);
}

static void render_voice(cem_voice *v, const float *ext, float *out, INT32 samples, float mix)
{
	const float pw = (float)v->pulse_width;
	const float dt = v->step;
	const float pulse_gain = (float)(PULSE_VOLUME * v->mixer_internal);
	const float tri_gain = v->tri ? (float)(TRIANGLE_VOLUME * v->mixer_internal) : 0.0f;
	const float saw_gain = v->saw ? (float)(SAWTOOTH_VOLUME * v->mixer_internal) : 0.0f;
	const float ext_gain = (float)(EXTERNAL_VOLUME * v->mixer_external);
	const float filt_freq = (float)v->filter_frequency;
	const float mod_gain = (float)(0.5 * v->filter_modulation);
	const float vca = (float)(v->volume * v->output_gain) * mix;
	const float dc_comp = pw + pw - 1.0f;

	for (INT32 i = 0; i < samples; i++)
	{
		const float p = v->phase;

		// ramp [-1, 1], falling discontinuity at wrap
		float ramp = 2.0f * p - 1.0f;
		ramp -= poly_blep(p, dt);

		// triangle [-1, 1]
		const float tri = 1.0f - 2.0f * fabsf(2.0f * p - 1.0f);

		// pulse derived from the triangle (configure_pulse_from_tri), with dc compensation
		float pulse = 0.0f;
		if (pw > 0.0f && pw < 1.0f) {
			const float q = fpmod1(p + 0.5f * pw);
			pulse = (q < pw) ? 1.0f : -1.0f;
			pulse += poly_blep(q, dt);
			pulse -= poly_blep(fpmod1(q + 1.0f - pw), dt);
			pulse -= dc_comp;
		}

		v->phase += dt;
		if (v->phase >= 1.0f) v->phase -= 1.0f;

		// mixer
		float x = ramp * saw_gain + tri * tri_gain + pulse * pulse_gain;
		if (ext) x += ext[i] * ext_gain;

		// filter cutoff, modulated by the triangle
		float fc = filt_freq + filt_freq * mod_gain * tri;
		if (fc != v->fc_last) recalc_filter(v, fc);

		// tiny noise so the filter can self-oscillate
		v->rng = v->rng * 1664525 + 1013904223;
		x += 0.000001f * ((float)(v->rng >> 8) / 8388608.0f - 1.0f);

		x *= v->gain_comp_scale;

		float sigma = v->beta[0] * v->state[0] + v->beta[1] * v->state[1] + v->beta[2] * v->state[2] + v->beta[3] * v->state[3];
		float u = tanhf((x - (float)v->filter_resonance * sigma) * v->alpha0);

		for (INT32 s = 0; s < 4; s++) {
			const float vn = (u - v->state[s]) * v->alpha[s];
			u = vn + v->state[s];
			v->state[s] = vn + u;
		}

		// ac coupling (11k internal resistor + external cap)
		v->hp_lp += (u - v->hp_lp) * hp_alpha;
		const float y = u - v->hp_lp;

		out[i] += y * vca;
	}
}

void cem3394_render(const float *ext, float *out, INT32 samples, float mix)
{
	for (INT32 c = 0; c < num_cem; c++)
		render_voice(&chips[c], ext, out, samples, mix);
}

static void voice_reset(cem_voice *v)
{
	memset(v, 0, sizeof(cem_voice));

	for (INT32 i = 0; i < 8; i++) v->cv[i] = 1e30; // force update

	v->vco_frequency = 500.0;
	v->filter_frequency = 1300.0;
	v->output_gain = 1.0;
	v->rng = 0x1234567;
	v->fc_last = -1.0f;

	for (INT32 i = 0; i < 8; i++) {
		// mimic MAME: everything starts at 0.0V
	}
}

void cem3394_reset()
{
	for (INT32 c = 0; c < num_cem; c++) {
		voice_reset(&chips[c]);
		for (INT32 i = 0; i < 8; i++)
			cem3394_set_voltage(c, i, 0.0);
		recalc_filter(&chips[c], (float)chips[c].filter_frequency);
	}
}

void cem3394_init(INT32 num_chips, INT32 sample_rate, double r_vco, double c_vco, double c_vcf, double c_ac)
{
	num_cem = (num_chips > MAX_CEM) ? MAX_CEM : num_chips;
	cem_rate = sample_rate;

	// datasheet equations for Fout at CV = 0 and Pzcv
	vco_zero_freq = 1.3 / (5.0 * r_vco * c_vco);
	filter_zero_freq = 4.3E-5 / c_vcf;

	const double R_AC = 11E3;
	hp_alpha = (float)(1.0 - exp(-1.0 / (R_AC * c_ac * sample_rate)));

	cem3394_reset();
}

void cem3394_exit()
{
	num_cem = 0;
}

void cem3394_scan(INT32 nAction, INT32 *pnMin)
{
	if (nAction & ACB_DRIVER_DATA) {
		for (INT32 c = 0; c < num_cem; c++) {
			ScanVar(&chips[c], sizeof(cem_voice), "CEM3394 voice");
		}
	}
}
