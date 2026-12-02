#pragma once

#include "Common.h"

//==============================================================================
/**
    An audio file. Short files are decoded into memory; long ones are streamed
    from disk through a memory-mapped reader (compressed formats are first
    transcoded once into a cached WAV file), so they don't occupy RAM.
*/
struct AudioAsset
{
    juce::File file;
    juce::AudioBuffer<float> buffer;                                    // in-memory audio (empty when streamed)
    mutable std::unique_ptr<juce::MemoryMappedAudioFormatReader> mapped; // streamed audio
    juce::int64 numSamples = 0;
    int numChannels = 0;
    double sampleRate = 44100.0;

    static constexpr int samplesPerPeak = 256;
    std::vector<std::pair<float, float>> peaks; // min/max per samplesPerPeak block

    bool   isStreamed() const        { return mapped != nullptr; }
    double getLengthSeconds() const  { return (double) numSamples / sampleRate; }
    float  getPeakLevel() const;
    void   computePeaks();

    /** Copies samples [start, start + num) into up to two destination channels (zero outside the file). */
    void read (float* const* dest, int numDestChannels, juce::int64 start, int num) const;
    /** Pages a region of a streamed file into memory ahead of playback. */
    void prefetch (juce::int64 start, juce::int64 num) const;
    /** Full in-memory copy (for offline processing). */
    juce::AudioBuffer<float> loadAll() const;
};

/** Offline DSP helpers used to derive processed copies of assets. */
namespace AudioOps
{
    /** WSOLA time-stretch: output length = input length * ratio, pitch unchanged. */
    juce::AudioBuffer<float> timeStretch (const juce::AudioBuffer<float>& in, double ratio);
    /** Resamples by `speed` (2 = twice as fast / half the length) with Lagrange interpolation. */
    juce::AudioBuffer<float> resample (const juce::AudioBuffer<float>& in, double speed);
    juce::AudioBuffer<float> reversed (const juce::AudioBuffer<float>& in);
    /** Sample positions of detected onsets (spectral-flux style energy detector). */
    std::vector<int> detectTransients (const juce::AudioBuffer<float>& in, double sampleRate, float sensitivity);
}

class AssetCache
{
public:
    AssetCache();

    /** Files longer than this are streamed from disk instead of loaded into memory. */
    static inline std::atomic<double> streamThresholdSeconds { 120.0 };

    std::shared_ptr<const AudioAsset> load (const juce::File& f, juce::String* error = nullptr, bool allowStreaming = true);

    /** Returns a processed version of `src` (cached): stretched by `stretch` (time ratio),
        transposed by `semitones`, optionally reversed. Returns src itself if no processing is needed. */
    std::shared_ptr<const AudioAsset> derive (const std::shared_ptr<const AudioAsset>& src,
                                              double stretch, double semitones, bool reverse);

    static std::shared_ptr<AudioAsset> fromBuffer (juce::AudioBuffer<float>&& buffer, double sampleRate, const juce::File& f = {});

    juce::AudioFormatManager& getFormatManager() { return formatManager; }
    static juce::File getStreamCacheFolder();

private:
    std::shared_ptr<AudioAsset> openStreamed (const juce::File& f, juce::String* error);
    std::shared_ptr<AudioAsset> streamOrKeep (juce::AudioBuffer<float>&& buffer, double sampleRate, const juce::File& original, const juce::String& key);

    juce::AudioFormatManager formatManager;
    std::map<juce::String, std::weak_ptr<const AudioAsset>> cache, derived;
};
