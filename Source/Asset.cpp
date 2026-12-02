#include "Asset.h"

//==============================================================================
float AudioAsset::getPeakLevel() const
{
    float peak = 0.0f;
    for (auto& p : peaks) peak = juce::jmax (peak, -p.first, p.second);
    return peak;
}

void AudioAsset::computePeaks()
{
    const auto numPeaks = (size_t) (numSamples / samplesPerPeak + 1);
    peaks.assign (numPeaks, { 0.0f, 0.0f });
    constexpr int chunk = samplesPerPeak * 256;
    juce::AudioBuffer<float> temp (2, chunk);
    for (juce::int64 pos = 0; pos < numSamples; pos += chunk)
    {
        const int n = (int) std::min<juce::int64> (chunk, numSamples - pos);
        const float* src[2];
        if (isStreamed())
        {
            read (temp.getArrayOfWritePointers(), 2, pos, n);
            src[0] = temp.getReadPointer (0); src[1] = temp.getReadPointer (1);
        }
        else
        {
            src[0] = buffer.getReadPointer (0) + pos;
            src[1] = buffer.getReadPointer (juce::jmin (1, numChannels - 1)) + pos;
        }
        for (int i = 0; i < n; i += samplesPerPeak)
        {
            const int m = juce::jmin (samplesPerPeak, n - i);
            auto r0 = juce::FloatVectorOperations::findMinAndMax (src[0] + i, m);
            auto r1 = juce::FloatVectorOperations::findMinAndMax (src[1] + i, m);
            peaks[(size_t) ((pos + i) / samplesPerPeak)] = { juce::jmin (r0.getStart(), r1.getStart()), juce::jmax (r0.getEnd(), r1.getEnd()) };
        }
    }
}

void AudioAsset::read (float* const* dest, int numDest, juce::int64 start, int num) const
{
    for (int ch = 0; ch < numDest; ++ch)
        juce::FloatVectorOperations::clear (dest[ch], num);
    const juce::int64 s0 = juce::jmax ((juce::int64) 0, start), s1 = juce::jmin (numSamples, start + num);
    if (s1 <= s0) return;
    const int offset = (int) (s0 - start), count = (int) (s1 - s0);

    if (isStreamed())
    {
        float* d[2] = { dest[0] + offset, dest[juce::jmin (1, numDest - 1)] + offset };
        mapped->read (d, juce::jmin (2, numDest), s0, count);
        if (numChannels == 1 && numDest > 1)
            juce::FloatVectorOperations::copy (dest[1] + offset, dest[0] + offset, count);
        return;
    }
    for (int ch = 0; ch < numDest; ++ch)
        juce::FloatVectorOperations::copy (dest[ch] + offset, buffer.getReadPointer (juce::jmin (ch, numChannels - 1)) + s0, count);
}

void AudioAsset::prefetch (juce::int64 start, juce::int64 num) const
{
    if (! isStreamed()) return;
    const juce::int64 s0 = juce::jmax ((juce::int64) 0, start), s1 = juce::jmin (numSamples, start + num);
    for (juce::int64 i = s0; i < s1; i += 1024)
        mapped->touchSample (i);
}

juce::AudioBuffer<float> AudioAsset::loadAll() const
{
    if (! isStreamed())
    {
        juce::AudioBuffer<float> copy (buffer);
        return copy;
    }
    juce::AudioBuffer<float> all (juce::jmax (1, numChannels), (int) numSamples);
    mapped->read (all.getArrayOfWritePointers(), all.getNumChannels(), 0, (int) numSamples);
    return all;
}

//==============================================================================
namespace AudioOps
{
juce::AudioBuffer<float> timeStretch (const juce::AudioBuffer<float>& in, double ratio)
{
    const int numCh = in.getNumChannels();
    const int inLen = in.getNumSamples();
    if (inLen == 0 || std::abs (ratio - 1.0) < 1.0e-4)
    {
        juce::AudioBuffer<float> copy (in);
        return copy;
    }

    constexpr int N = 2048, Hs = N / 2, tolerance = 384, decim = 4;
    const double Ha = Hs / ratio;
    const int outLen = (int) std::ceil (inLen * ratio);
    juce::AudioBuffer<float> out (numCh, outLen + N);
    out.clear();

    // mono analysis signal
    std::vector<float> mono ((size_t) inLen + (size_t) (2 * N + 2 * tolerance), 0.0f);
    for (int ch = 0; ch < numCh; ++ch)
    {
        auto* s = in.getReadPointer (ch);
        for (int i = 0; i < inLen; ++i) mono[(size_t) i] += s[i];
    }

    std::vector<float> window ((size_t) N);
    for (int i = 0; i < N; ++i)
        window[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) N);

    auto sampleAt = [&] (int ch, int idx) { return (idx >= 0 && idx < inLen) ? in.getReadPointer (ch)[idx] : 0.0f; };
    auto monoAt = [&] (int idx) { return (idx >= 0 && idx < inLen) ? mono[(size_t) idx] : 0.0f; };

    int prevPos = 0;
    for (int k = 0; ; ++k)
    {
        const int outPos = k * Hs;
        if (outPos >= outLen) break;
        const int nominal = (int) std::lround (k * Ha);

        int best = nominal;
        if (k > 0)
        {
            const int natural = prevPos + Hs;
            double bestCorr = -1.0e30;
            for (int d = -tolerance; d <= tolerance; d += 2)
            {
                const int cand = nominal + d;
                double corr = 0.0;
                for (int i = 0; i < Hs; i += decim)
                    corr += (double) monoAt (natural + i) * (double) monoAt (cand + i);
                if (corr > bestCorr) { bestCorr = corr; best = cand; }
            }
        }
        prevPos = best;

        for (int ch = 0; ch < numCh; ++ch)
        {
            auto* o = out.getWritePointer (ch);
            for (int i = 0; i < N && outPos + i < out.getNumSamples(); ++i)
                o[outPos + i] += window[(size_t) i] * sampleAt (ch, best + i);
        }
    }

    out.setSize (numCh, outLen, true);
    return out;
}

juce::AudioBuffer<float> resample (const juce::AudioBuffer<float>& in, double speed)
{
    const int numCh = in.getNumChannels();
    const int inLen = in.getNumSamples();
    if (std::abs (speed - 1.0) < 1.0e-6)
    {
        juce::AudioBuffer<float> copy (in);
        return copy;
    }
    const int outLen = juce::jmax (1, (int) std::floor (inLen / speed) - 4);
    juce::AudioBuffer<float> out (numCh, outLen);
    for (int ch = 0; ch < numCh; ++ch)
    {
        juce::LagrangeInterpolator interp;
        interp.process (speed, in.getReadPointer (ch), out.getWritePointer (ch), outLen);
    }
    return out;
}

juce::AudioBuffer<float> reversed (const juce::AudioBuffer<float>& in)
{
    juce::AudioBuffer<float> out (in);
    out.reverse (0, out.getNumSamples());
    return out;
}

std::vector<int> detectTransients (const juce::AudioBuffer<float>& in, double sampleRate, float sensitivity)
{
    // energy envelope in 512-sample hops; onset where energy rises sharply above its local mean
    constexpr int hop = 512;
    const int numHops = in.getNumSamples() / hop;
    std::vector<float> energy ((size_t) juce::jmax (0, numHops), 0.0f);
    for (int h = 0; h < numHops; ++h)
    {
        float e = 0;
        for (int ch = 0; ch < in.getNumChannels(); ++ch)
            e += in.getRMSLevel (ch, h * hop, hop);
        energy[(size_t) h] = e;
    }

    std::vector<int> onsets;
    const float threshold = juce::jmap (juce::jlimit (0.0f, 1.0f, sensitivity), 3.0f, 1.25f);
    const int minGapHops = juce::jmax (1, (int) (0.06 * sampleRate / hop));
    int lastOnset = -minGapHops;
    for (int h = 1; h < numHops; ++h)
    {
        float mean = 0; int count = 0;
        for (int j = juce::jmax (0, h - 8); j < h; ++j) { mean += energy[(size_t) j]; ++count; }
        mean = count > 0 ? mean / (float) count : 0.0f;
        const float rise = energy[(size_t) h] - energy[(size_t) h - 1];
        if (energy[(size_t) h] > mean * threshold + 0.005f && rise > 0.0f && h - lastOnset >= minGapHops)
        {
            onsets.push_back (h * hop);
            lastOnset = h;
        }
    }
    return onsets;
}
}

//==============================================================================
AssetCache::AssetCache()
{
    formatManager.registerBasicFormats();
}

std::shared_ptr<AudioAsset> AssetCache::fromBuffer (juce::AudioBuffer<float>&& buffer, double sampleRate, const juce::File& f)
{
    auto a = std::make_shared<AudioAsset>();
    a->file = f;
    a->sampleRate = sampleRate;
    a->buffer = std::move (buffer);
    a->numSamples = a->buffer.getNumSamples();
    a->numChannels = a->buffer.getNumChannels();
    a->computePeaks();
    return a;
}

juce::File AssetCache::getStreamCacheFolder()
{
    auto f = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("JuceDAW-stream-cache");
    f.createDirectory();
    return f;
}

static bool writeFloatWav (const juce::File& target, const juce::AudioBuffer<float>& b, double sampleRate)
{
    target.deleteFile();
    std::unique_ptr<juce::OutputStream> out (target.createOutputStream());
    if (out == nullptr) return false;
    juce::WavAudioFormat wav;
    auto opts = juce::AudioFormatWriterOptions{}.withSampleRate (sampleRate).withNumChannels (b.getNumChannels()).withBitsPerSample (32)
                                                 .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);
    auto writer = wav.createWriterFor (out, opts);
    return writer != nullptr && writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
}

std::shared_ptr<AudioAsset> AssetCache::openStreamed (const juce::File& f, juce::String* error)
{
    juce::File source = f;
    auto* format = formatManager.findFormatForFileExtension (f.getFileExtension());
    std::unique_ptr<juce::MemoryMappedAudioFormatReader> reader (format != nullptr ? format->createMemoryMappedReader (f) : nullptr);

    if (reader == nullptr || ! reader->mapEntireFile())
    {
        // compressed format: transcode once into a float WAV cache file that can be memory-mapped
        source = getStreamCacheFolder().getChildFile (juce::String::toHexString (f.getFullPathName().hashCode64())
                                                        + "_" + juce::String (f.getLastModificationTime().toMilliseconds()) + ".wav");
        if (! source.existsAsFile())
        {
            std::unique_ptr<juce::AudioFormatReader> in (formatManager.createReaderFor (f));
            if (in == nullptr) { if (error) *error = "Could not read audio file: " + f.getFullPathName(); return nullptr; }
            juce::AudioBuffer<float> all ((int) juce::jlimit (1u, 2u, in->numChannels), (int) in->lengthInSamples);
            in->read (&all, 0, all.getNumSamples(), 0, true, all.getNumChannels() > 1);
            if (! writeFloatWav (source, all, in->sampleRate)) { if (error) *error = "Could not write the stream cache"; return nullptr; }
        }
        juce::WavAudioFormat wav;
        reader.reset (wav.createMemoryMappedReader (source));
        if (reader == nullptr || ! reader->mapEntireFile()) { if (error) *error = "Could not memory-map " + source.getFullPathName(); return nullptr; }
    }

    auto a = std::make_shared<AudioAsset>();
    a->file = f;
    a->sampleRate = reader->sampleRate > 0 ? reader->sampleRate : 44100.0;
    a->numSamples = reader->lengthInSamples;
    a->numChannels = (int) juce::jlimit (1u, 2u, reader->numChannels);
    a->mapped = std::move (reader);
    a->computePeaks();
    return a;
}

std::shared_ptr<AudioAsset> AssetCache::streamOrKeep (juce::AudioBuffer<float>&& b, double sr, const juce::File& original, const juce::String& key)
{
    if (b.getNumSamples() / sr <= streamThresholdSeconds.load())
        return fromBuffer (std::move (b), sr, original);
    auto cacheFile = getStreamCacheFolder().getChildFile ("derived_" + juce::String::toHexString (key.hashCode64()) + ".wav");
    if (! writeFloatWav (cacheFile, b, sr))
        return fromBuffer (std::move (b), sr, original);
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::MemoryMappedAudioFormatReader> reader (wav.createMemoryMappedReader (cacheFile));
    if (reader == nullptr || ! reader->mapEntireFile())
        return fromBuffer (std::move (b), sr, original);
    auto a = std::make_shared<AudioAsset>();
    a->file = original;
    a->sampleRate = sr;
    a->numSamples = reader->lengthInSamples;
    a->numChannels = (int) reader->numChannels;
    a->mapped = std::move (reader);
    a->computePeaks();
    return a;
}

std::shared_ptr<const AudioAsset> AssetCache::load (const juce::File& f, juce::String* error, bool allowStreaming)
{
    const auto key = f.getFullPathName() + (allowStreaming ? "" : "|mem");
    if (auto it = cache.find (key); it != cache.end())
        if (auto existing = it->second.lock())
            return existing;

    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (f));
    if (reader == nullptr)
    {
        if (error != nullptr) *error = "Could not read audio file: " + f.getFullPathName();
        return nullptr;
    }

    std::shared_ptr<const AudioAsset> asset;
    const double sr = reader->sampleRate > 0 ? reader->sampleRate : 44100.0;
    if (allowStreaming && (double) reader->lengthInSamples / sr > streamThresholdSeconds.load())
    {
        reader.reset();
        asset = openStreamed (f, error);
        if (asset == nullptr) return nullptr;
    }
    else
    {
        const auto numSamples = (int) std::min<juce::int64> (reader->lengthInSamples, (juce::int64) (std::numeric_limits<int>::max() / 2));
        juce::AudioBuffer<float> buffer (juce::jlimit (1, 2, (int) reader->numChannels), numSamples);
        reader->read (&buffer, 0, numSamples, 0, true, buffer.getNumChannels() > 1);
        asset = fromBuffer (std::move (buffer), sr, f);
    }
    cache[key] = asset;
    return asset;
}

std::shared_ptr<const AudioAsset> AssetCache::derive (const std::shared_ptr<const AudioAsset>& src,
                                                      double stretch, double semitones, bool reverse)
{
    if (src == nullptr)
        return nullptr;
    stretch = juce::jlimit (0.25, 4.0, stretch);
    if (std::abs (stretch - 1.0) < 1.0e-4 && std::abs (semitones) < 1.0e-3 && ! reverse)
        return src;

    const auto key = src->file.getFullPathName() + "|" + juce::String::toHexString ((juce::pointer_sized_int) src.get())
                       + "|" + juce::String (stretch, 5) + "|" + juce::String (semitones, 3) + "|" + (reverse ? "r" : "f");
    if (auto it = derived.find (key); it != derived.end())
        if (auto existing = it->second.lock())
            return existing;

    juce::AudioBuffer<float> work = src->loadAll();
    if (reverse) work = AudioOps::reversed (work);
    const double pitchFactor = std::pow (2.0, semitones / 12.0);
    // stretch by (stretch * pitch) then resample by pitch: duration = stretch, pitch shifted by `semitones`
    work = AudioOps::timeStretch (work, stretch * pitchFactor);
    work = AudioOps::resample (work, pitchFactor);

    auto asset = streamOrKeep (std::move (work), src->sampleRate, src->file, key);
    derived[key] = asset;
    return asset;
}
