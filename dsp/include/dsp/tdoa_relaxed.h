// Optional relaxation of one TDOA estimator rule, without changing tdoa.c.
//
// dsp_tdoa_estimate() refuses with DSP_TDOA_PEAK_OUT_OF_RANGE when the strongest
// correlation value over the WHOLE window lies outside the physical lag range, even if
// there is a good peak inside it. With closely spaced mics (6.5 cm: about +-4 allowed
// lags out of +-139 in a 7 ms window) ringing, tones or echoes often produce such an
// out-of-range maximum, and real impacts get refused.
//
// dsp_tdoa_accept_in_range() turns that refusal into a result from the best IN-RANGE
// peak (already computed by the estimator: raw_lag_samples), applying the same skew,
// range check and angle formula as tdoa.c. The caller should treat it as lower quality
// (the result's confidence is scaled by in-range peak / global peak).
// Only call it when result->status == DSP_TDOA_PEAK_OUT_OF_RANGE.
#ifndef DSP_TDOA_RELAXED_H
#define DSP_TDOA_RELAXED_H

#include "dsp/tdoa.h"

#include <math.h>
#include <stdbool.h>

static inline bool dsp_tdoa_accept_in_range(const struct dsp_tdoa_config *cfg, struct dsp_tdoa_result *r)
{
    if (r->status != DSP_TDOA_PEAK_OUT_OF_RANGE || !isfinite(r->raw_lag_samples) || !(r->peak_value > 0.0)) {
        return false;
    }
    if (r->peak_to_rms < cfg->min_peak_to_rms) {
        r->status = DSP_TDOA_WEAK_PEAK;   // what tdoa.c would have checked next
        return false;
    }
    double max_tdoa = cfg->mic_spacing_m / cfg->speed_of_sound_mps + cfg->bound_tolerance_samples / cfg->sample_rate_hz;
    double tdoa = r->raw_lag_samples / cfg->sample_rate_hz + cfg->channel_skew_s;
    if (fabs(tdoa) > max_tdoa) {
        r->status = DSP_TDOA_TDOA_OUT_OF_RANGE;
        return false;
    }
    double x = -cfg->speed_of_sound_mps * tdoa / cfg->mic_spacing_m;
    if (x > 1.0) {
        x = 1.0;
        r->flags |= DSP_TDOA_FLAG_CLAMPED;
    } else if (x < -1.0) {
        x = -1.0;
        r->flags |= DSP_TDOA_FLAG_CLAMPED;
    }
    r->tdoa_s = tdoa;
    r->angle_deg = asin(x) * 180.0 / 3.14159265358979323846;
    if (r->global_peak_value > 0.0) {
        r->confidence *= r->peak_value / r->global_peak_value;   // weaker than something outside the range
    }
    r->flags |= DSP_TDOA_FLAG_AMBIGUOUS;
    r->status = DSP_TDOA_OK;
    return true;
}

#endif
