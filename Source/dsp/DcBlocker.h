#pragma once

#include <algorithm>
#include <cmath>

namespace sdtune
{

/**
 * 1st-order 5.0 Hz input DC-offset blocker (Module 0).
 * Formula: r = clamp(1.0 - 2*pi*5.0/fs, 0.90, 0.99999)
 *          y[n] = x[n] - x[n-1] + r * y[n-1]
 */
class DcBlocker
{
public:
    void prepare(double sampleRate) noexcept
    {
        const double sr = (sampleRate > 0.0) ? sampleRate : 44100.0;
        constexpr double kTwoPi = 6.28318530717958647692;
        const double r = 1.0 - (kTwoPi * 5.0 / sr);
        coeffR = std::clamp(r, 0.90, 0.99999);
        reset();
    }

    void reset() noexcept
    {
        xPrevL = 0.0;
        xPrevR = 0.0;
        yPrevL = 0.0;
        yPrevR = 0.0;
    }

    void processSample(float& l, float& r) noexcept
    {
        const double inL = static_cast<double>(l);
        const double yL  = inL - xPrevL + coeffR * yPrevL;
        xPrevL = inL;
        yPrevL = yL;
        l = static_cast<float>(yL);

        const double inR = static_cast<double>(r);
        const double yR  = inR - xPrevR + coeffR * yPrevR;
        xPrevR = inR;
        yPrevR = yR;
        r = static_cast<float>(yR);
    }

private:
    double coeffR = 0.9993455;
    double xPrevL = 0.0;
    double xPrevR = 0.0;
    double yPrevL = 0.0;
    double yPrevR = 0.0;
};

} // namespace sdtune
