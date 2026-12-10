#pragma once

#include <algorithm>
#include <cmath>

namespace sdtune
{

/**
 * Zero-latency 2-stage Transparent Safety Limiter (Module 5):
 *  1) Stereo-linked Soft-Knee 1st-order IIR limiter (-0.3 dBFS thresh, 3.0 dB knee, 0.05 ms att, 50.0 ms rel)
 *  2) Final hard clamp at 0.0 dBFS [-1.0f, +1.0f] (+ non-finite guard)
 */
class SafetyLimiter
{
public:
    static constexpr double kThresholdDb = -0.3;
    static constexpr double kKneeWidthDb =  3.0;
    static constexpr double kAttackSec   =  0.00005; // 0.05 ms
    static constexpr double kReleaseSec  =  0.050;   // 50.0 ms
    // Linear value of the knee start (-1.8 dBFS): 10^(-1.8/20).
    static constexpr double kKneeStartLinear = 0.8128305161640993;

    void prepare(double sampleRate) noexcept
    {
        const double sr = (sampleRate > 0.0) ? sampleRate : 44100.0;
        attCoeff = std::exp(-1.0 / (kAttackSec * sr));
        relCoeff = std::exp(-1.0 / (kReleaseSec * sr));
        reset();
    }

    void reset() noexcept
    {
        envGrDb = 0.0;
    }

    void processSample(float& left, float& right) noexcept
    {
        if (!std::isfinite(left))  left  = 0.0f;
        if (!std::isfinite(right)) right = 0.0f;

        const double peak = static_cast<double>(std::max(std::abs(left), std::abs(right)));

        constexpr double halfKnee = kKneeWidthDb * 0.5;
        constexpr double kneeStart = kThresholdDb - halfKnee; // -1.8 dBFS
        constexpr double kneeEnd   = kThresholdDb + halfKnee; // +1.2 dBFS

        double targetGrDb = 0.0;
        // M4: below the knee start the gain reduction is zero by definition,
        // so the log10 is skipped unless the peak can reach the knee.
        // Bit-identical to the previous computation.
        if (peak > kKneeStartLinear)
        {
            const double peakDb = 20.0 * std::log10(std::max(peak, 1.0e-6));
            if (peakDb > kneeStart)
            {
                if (peakDb < kneeEnd)
                {
                    const double d = peakDb - kneeStart;
                    targetGrDb = (d * d) / (2.0 * kKneeWidthDb);
                }
                else
                {
                    targetGrDb = peakDb - kThresholdDb;
                }
            }
        }

        const double coeff = (targetGrDb > envGrDb) ? attCoeff : relCoeff;
        envGrDb = coeff * envGrDb + (1.0 - coeff) * targetGrDb;

        if (targetGrDb == 0.0 && envGrDb < 1.0e-5)
            envGrDb = 0.0;

        if (envGrDb > 1.0e-5)
        {
            const float gain = static_cast<float>(std::pow(10.0, -envGrDb * 0.05));
            left  *= gain;
            right *= gain;
        }

        // Stage 2: Hard clamp safety guard at 0.0 dBFS
        left  = std::clamp(left,  -1.0f, 1.0f);
        right = std::clamp(right, -1.0f, 1.0f);
    }

    float getCurrentGrDb() const noexcept
    {
        return static_cast<float>(envGrDb);
    }

private:
    double attCoeff = 0.66;
    double relCoeff = 0.9995;
    double envGrDb  = 0.0;
};

} // namespace sdtune
