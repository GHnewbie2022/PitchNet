// Export to 16 and 24 bits (Utils/Requantize.h; the user, 2026-12-07:
// "24 轉 16 要加入高品質 dither，16 轉 24 不用"): rounded to the file's own
// steps, TPDF dither at 16 bits only, as the file reads back.
#include "TestAssert.h"

#include "../Source/Utils/Requantize.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 48000;
constexpr int kSamples = kRate * 2;

std::vector<float> sine(double hz, double level)
{
    std::vector<float> x(kSamples);
    for (int i = 0; i < kSamples; ++i)
        x[static_cast<size_t>(i)] = static_cast<float>(level * std::sin(2 * kPi * hz * i / kRate));
    return x;
}

/** What the file holds, back as floats of its steps. */
std::vector<double> quantized(const std::vector<float>& x, int bits)
{
    std::vector<int> ints(x.size());
    std::uint32_t seed = requantize::kSeed;
    requantize::channel(x.data(), ints.data(), static_cast<int>(x.size()), bits, seed);
    std::vector<double> y(x.size());
    for (size_t i = 0; i < x.size(); ++i)
        y[i] = static_cast<double>(ints[i] >> (32 - bits)) / std::ldexp(1.0, bits - 1);
    return y;
}

/** Level of `hz` in `y`, dB re full scale (Hann-windowed DFT bin). */
double toneDb(const std::vector<double>& y, double hz)
{
    double re = 0.0, im = 0.0, weight = 0.0;
    for (int i = 0; i < kSamples; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos(2 * kPi * i / kSamples);
        weight += w;
        re += w * y[static_cast<size_t>(i)] * std::cos(2 * kPi * hz * i / kRate);
        im += w * y[static_cast<size_t>(i)] * std::sin(2 * kPi * hz * i / kRate);
    }
    return 20.0 * std::log10(2.0 * std::sqrt(re * re + im * im) / weight + 1e-30);
}

// 16 bits: a 1 kHz tone at a third of a step (below what 16 bits can hold
// without dither) comes through at its level, with no harmonics: the error
// is noise of half a step RMS, no DC.
void dithersSixteen()
{
    const double lsb = 1.0 / 32768.0;
    const auto x = sine(1000.0, lsb / 3.0);
    const auto y = quantized(x, 16);
    double mean = 0.0, power = 0.0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        const double e = y[i] - x[i];
        mean += e;
        power += e * e;
    }
    mean /= static_cast<double>(x.size());
    const double rms = std::sqrt(power / static_cast<double>(x.size())) / lsb;
    const double tone = toneDb(y, 1000.0) - 20.0 * std::log10(lsb / 3.0);
    const double third = toneDb(y, 3000.0) - 20.0 * std::log10(lsb / 3.0);
    std::printf("  16 bits: error %.3f steps RMS, DC %.4f steps; 1 kHz %+.2f dB, 3 kHz %.1f dB\n", rms,
                mean / lsb, tone, third);
    CHECK(std::abs(rms - 0.5) < 0.01);
    CHECK(std::abs(mean / lsb) < 0.01);
    CHECK(std::abs(tone) < 1.0);
    CHECK(third < -25.0);
}

// 24 bits: rounded to the nearest step, nothing added.
void roundsTwentyFour()
{
    const double lsb = 1.0 / 8388608.0;
    const auto x = sine(1000.0, 0.5);
    const auto y = quantized(x, 24);
    double worst = 0.0, mean = 0.0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        worst = std::max(worst, std::abs(y[i] - x[i]) / lsb);
        mean += (y[i] - x[i]) / lsb;
    }
    mean /= static_cast<double>(x.size());
    std::printf("  24 bits: error at most %.3f steps, mean %.4f\n", worst, mean);
    CHECK(worst <= 0.5 + 1e-9);
    CHECK(std::abs(mean) < 0.01);
}

// Full scale and beyond hold to the end steps.
void clipsAtTheEnds()
{
    const std::vector<float> x{1.0f, 1.5f, -1.0f, -1.5f};
    std::vector<int> ints(x.size());
    std::uint32_t seed = requantize::kSeed;
    requantize::channel(x.data(), ints.data(), 4, 24, seed);
    CHECK((ints[0] >> 8) == 8388607 && (ints[1] >> 8) == 8388607);
    CHECK((ints[2] >> 8) == -8388608 && (ints[3] >> 8) == -8388608);
}

// Through a real WAV writer and back: the steps written are the steps read,
// and the same audio exported twice is the same file.
void throughAFile()
{
    const auto x = sine(440.0, 0.25);
    juce::AudioBuffer<float> audio(1, kSamples);
    for (int i = 0; i < kSamples; ++i)
        audio.setSample(0, i, x[static_cast<size_t>(i)]);
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("RequantizeTests");
    dir.createDirectory();
    juce::WavAudioFormat wav;
    const auto writeOnce = [&](const juce::File& file) {
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
        auto writer = wav.createWriterFor(
            stream, juce::AudioFormatWriterOptions{}.withSampleRate(kRate).withNumChannels(1).withBitsPerSample(16));
        CHECK(writer != nullptr && requantize::write(*writer, audio, 16));
    };
    const auto a = dir.getChildFile("a.wav"), b = dir.getChildFile("b.wav");
    writeOnce(a);
    writeOnce(b);
    CHECK(a.hasIdenticalContentTo(b));
    std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(new juce::FileInputStream(a), true));
    CHECK(reader != nullptr && reader->lengthInSamples == kSamples);
    juce::AudioBuffer<float> back(1, kSamples);
    reader->read(&back, 0, kSamples, 0, true, false);
    const auto y = quantized(x, 16);
    double worst = 0.0;
    for (int i = 0; i < kSamples; ++i)
        worst = std::max(worst, std::abs(back.getSample(0, i) - y[static_cast<size_t>(i)]));
    CHECK(worst < 1e-9);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juce;
    dithersSixteen();
    roundsTwentyFour();
    clipsAtTheEnds();
    throughAFile();
    std::printf("RequantizeTests passed\n");
    return 0;
}
