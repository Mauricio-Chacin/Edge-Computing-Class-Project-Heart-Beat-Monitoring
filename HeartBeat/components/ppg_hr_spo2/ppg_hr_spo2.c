////////////////////////////////////////////////////////////////////////////////////
//                                                                                //
//      ppg_hr_spo2.c: Heart Rate and SpO2 Algorithm                              //
//                                                                                //
//      Description: Turns raw infrared (IR) and red light samples from the       //
//                   MAX30102 into a heart rate (BPM) and blood oxygen (SpO2)     //
//                   value once per second. The baseline is removed with a 1 s    //
//                   moving average, heartbeats are found in the IR pulse, and    //
//                   SpO2 comes from the ratio of the red and IR pulses. See      //
//                   ppg_hr_spo2.h for how to use it.                             //
//                                                                                //
//      Name: Gianluca                                                            //
//                                                                                //
//      Date: December 18, 2026                                                   //
//                                                                                //
////////////////////////////////////////////////////////////////////////////////////

#include "ppg_hr_spo2.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define EXTRA_BEFORE   (PPG_MA_SIZE / 2)               // samples before the window, needed by the moving average
#define EXTRA          (PPG_MA_SIZE - 1)               // extra samples around a window (5 before, 4 after)
#define FULL_OUTPUT    (PPG_BUF_LEN + EXTRA_BEFORE)    // first full 10 s result after 114 samples (about 11.4 s)

////////////////////////////////////////////////////////////////////////////////////
// Function:    ppg_init                                                          //
// Description: Clears the sample buffer and the sample counter so the algorithm  //
//              starts from an empty window.                                      //
// Parameters:  s - pointer to the algorithm state to reset.                      //
// Returns:     void.                                                             //
////////////////////////////////////////////////////////////////////////////////////
void ppg_init(ppg_state_t *s)
{
    memset(s, 0, sizeof(*s));
}

////////////////////////////////////////////////////////////////////////////////////
// Function:    mean                                                              //
// Description: Computes the average of an array of samples.                      //
// Parameters:  x - pointer to the samples. n - number of samples.                //
// Returns:     The mean (double) of the samples.                                 //
////////////////////////////////////////////////////////////////////////////////////
static double mean(const float *x, int n)
{
    double sum = 0.0;
    for (int i = 0; i < n; i++) sum += x[i];
    return sum / n;
}

////////////////////////////////////////////////////////////////////////////////////
// Function:    rms                                                               //
// Description: Computes the root mean square of an array of samples. Used as the //
//              size (AC part) of the pulse.                                      //
// Parameters:  x - pointer to the samples. n - number of samples.                //
// Returns:     The RMS value (double) of the samples.                            //
////////////////////////////////////////////////////////////////////////////////////
static double rms(const float *x, int n)
{
    double sum = 0.0;
    for (int i = 0; i < n; i++) sum += (double)x[i] * x[i];
    return sqrt(sum / n);
}

////////////////////////////////////////////////////////////////////////////////////
// Function:    std_dev                                                           //
// Description: Computes the standard deviation of an array of samples.           //
// Parameters:  x - pointer to the samples. n - number of samples.                //
// Returns:     The standard deviation (double) of the samples.                   //
////////////////////////////////////////////////////////////////////////////////////
static double std_dev(const float *x, int n)
{
    double m = mean(x, n);
    double sum = 0.0;
    for (int i = 0; i < n; i++) sum += (x[i] - m) * (x[i] - m);
    return sqrt(sum / n);
}

////////////////////////////////////////////////////////////////////////////////////
// Function:    remove_baseline                                                   //
// Description: Subtracts a centred 10-sample (1 s) moving average from each raw  //
//              sample. This removes the slow baseline from finger pressure and   //
//              leaves only the heartbeat pulse.                                  //
// Parameters:  raw - raw samples (n + 9 of them, for the moving average). pulse  //
//              - output array for the n pulse samples. n - window length in      //
//              samples.                                                          //
// Returns:     void. On completion, pulse holds the baseline-free signal.        //
////////////////////////////////////////////////////////////////////////////////////
static void remove_baseline(const float *raw, float *pulse, int n)
{
    for (int k = 0; k < n; k++) {
        int first = k;                                    // the 10 samples around window sample k
        double avg = 0.0;
        for (int j = first; j < first + PPG_MA_SIZE; j++) avg += raw[j];
        avg /= PPG_MA_SIZE;
        pulse[k] = (float)(raw[EXTRA_BEFORE + k] - avg);
    }
}

////////////////////////////////////////////////////////////////////////////////////
// Function:    prominence                                                        //
// Description: Measures how much the peak at position p rises above the higher   //
//              of the two valleys on either side of it.                          //
// Parameters:  x - pointer to the pulse signal. n - number of samples. p - index //
//              of the peak.                                                      //
// Returns:     The prominence (float) of the peak.                               //
////////////////////////////////////////////////////////////////////////////////////
static float prominence(const float *x, int n, int p)
{
    float left_min = x[p], right_min = x[p];
    for (int j = p; j >= 0 && x[j] <= x[p]; j--) if (x[j] < left_min) left_min = x[j];
    for (int j = p; j < n && x[j] <= x[p]; j++)  if (x[j] < right_min) right_min = x[j];
    return x[p] - fmaxf(left_min, right_min);
}

////////////////////////////////////////////////////////////////////////////////////
// Function:    find_beats                                                        //
// Description: Finds the heartbeats in the pulse signal. Every local maximum is  //
//              a candidate; the tallest are kept first and any candidate closer  //
//              than 0.4 s to a kept one is dropped. Peaks that do not stand out  //
//              by at least 0.3 times the signal's standard deviation are         //
//              rejected.                                                         //
// Parameters:  x - pointer to the IR pulse signal. n - number of samples. beats  //
//              - output array for the beat positions.                            //
// Returns:     The number (int) of beats found. beats[] holds their sample       //
//              positions.                                                        //
////////////////////////////////////////////////////////////////////////////////////
static int find_beats(const float *x, int n, int *beats)
{
    // 1) every local maximum is a candidate
    int cand[PPG_MAX_BEATS];
    bool alive[PPG_MAX_BEATS];
    int nc = 0;
    for (int i = 1; i < n - 1; i++) {
        if (x[i - 1] < x[i] && x[i] >= x[i + 1]) {
            alive[nc] = true;
            cand[nc++] = i;
        }
    }

    // 2) take the tallest candidate, remove the ones closer than the minimum gap, and repeat
    bool kept[PPG_MAX_BEATS] = { false };
    while (true) {
        int tallest = -1;
        for (int k = 0; k < nc; k++) {
            if (alive[k] && (tallest < 0 || x[cand[k]] > x[cand[tallest]])) tallest = k;
        }
        if (tallest < 0) break;
        kept[tallest] = true;
        for (int k = 0; k < nc; k++) {
            if (abs(cand[k] - cand[tallest]) < PPG_MIN_PEAK_GAP) alive[k] = false;
        }
    }

    // 3) keep only the peaks that stand out enough from the valleys around them
    float min_prominence = PPG_PROMINENCE * (float)std_dev(x, n);
    int count = 0;
    for (int k = 0; k < nc; k++) {
        if (kept[k] && prominence(x, n, cand[k]) >= min_prominence) beats[count++] = cand[k];
    }
    return count;
}

////////////////////////////////////////////////////////////////////////////////////
// Function:    calc_bpm                                                          //
// Description: Converts beat positions into a heart rate: BPM = 60 / average     //
//              time between beats (in seconds).                                  //
// Parameters:  beats - sample positions of the beats. count - number of beats    //
//              (at least 3).                                                     //
// Returns:     The heart rate (float) in BPM.                                    //
////////////////////////////////////////////////////////////////////////////////////
static float calc_bpm(const int *beats, int count)
{
    double avg_gap_s = (double)(beats[count - 1] - beats[0]) / (count - 1) / PPG_SAMPLE_RATE_HZ;
    return (float)(60.0 / avg_gap_s);
}

////////////////////////////////////////////////////////////////////////////////////
// Function:    calc_spo2                                                         //
// Description: Estimates SpO2 from the ratio of ratios: R = (AC_red / DC_red) /  //
//              (AC_IR / DC_IR) and SpO2 = 110 - 25R. AC is the RMS of the pulse  //
//              and DC is the mean of the raw signal. Uses a generic formula and  //
//              is not calibrated.                                                //
// Parameters:  ir, red - raw samples of the window. pulse_ir, pulse_red -        //
//              baseline-free pulse signals. n - window length in samples.        //
// Returns:     The SpO2 estimate (float) in %. Returns 0 if the IR pulse is      //
//              flat.                                                             //
////////////////////////////////////////////////////////////////////////////////////
static float calc_spo2(const float *ir, const float *red, const float *pulse_ir, const float *pulse_red, int n)
{
    double ac_ir = rms(pulse_ir, n);
    double ac_red = rms(pulse_red, n);
    double dc_ir = mean(&ir[EXTRA_BEFORE], n);
    double dc_red = mean(&red[EXTRA_BEFORE], n);
    if (ac_ir == 0.0) return 0.0f;
    double R = (ac_red / dc_red) / (ac_ir / dc_ir);
    return (float)(PPG_SPO2_A - PPG_SPO2_B * R);
}

////////////////////////////////////////////////////////////////////////////////////
// Function:    ppg_push                                                          //
// Description: Adds one raw IR and red sample to the buffer. Once per second it  //
//              processes the newest window (5 s at first, growing by 1 s with    //
//              each new result up to 10 s) and produces a new BPM and SpO2       //
//              result. Call it every 100 ms.                                     //
// Parameters:  s - pointer to the algorithm state. ir, red - newest raw MAX30102 //
//              samples. out - pointer to the result to fill.                     //
// Returns:     true when *out holds a new result, otherwise false.               //
////////////////////////////////////////////////////////////////////////////////////
bool ppg_push(ppg_state_t *s, uint32_t ir, uint32_t red, ppg_result_t *out)
{
    // slide the buffer by one sample and add the new one
    memmove(&s->ir[0], &s->ir[1], (PPG_BUF_LEN - 1) * sizeof(float));
    memmove(&s->red[0], &s->red[1], (PPG_BUF_LEN - 1) * sizeof(float));
    s->ir[PPG_BUF_LEN - 1] = (float)ir;
    s->red[PPG_BUF_LEN - 1] = (float)red;
    s->count++;

    // one result per second
    if (s->count % PPG_SAMPLE_RATE_HZ != FULL_OUTPUT % PPG_SAMPLE_RATE_HZ) return false;

    // window length: whatever has been collected so far, from 5 s up to 10 s
    int n = (int)s->count - EXTRA - EXTRA_BEFORE;
    if (n < PPG_MIN_SAMPLES) return false;
    if (n > PPG_WINDOW_SAMPLES) n = PPG_WINDOW_SAMPLES;

    // the window is the newest n + 9 samples at the end of the buffer
    const float *ir_win = &s->ir[PPG_BUF_LEN - (n + EXTRA)];
    const float *red_win = &s->red[PPG_BUF_LEN - (n + EXTRA)];

    float pulse_ir[PPG_WINDOW_SAMPLES], pulse_red[PPG_WINDOW_SAMPLES];
    remove_baseline(ir_win, pulse_ir, n);
    remove_baseline(red_win, pulse_red, n);

    out->spo2 = calc_spo2(ir_win, red_win, pulse_ir, pulse_red, n);
    out->full_window = (n == PPG_WINDOW_SAMPLES);

    int beats[PPG_MAX_BEATS];
    int count = find_beats(pulse_ir, n, beats);
    out->bpm_valid = (count >= 3);
    out->bpm = out->bpm_valid ? calc_bpm(beats, count) : 0.0f;
    return true;
}
