#pragma once

#include "Common.h"

/**
    Video support through the ffmpeg / ffprobe command-line tools (found on the PATH).

    VideoDecoder decodes frames on a background thread: the UI asks for a time, the
    decoder keeps one ffmpeg process streaming raw BGRA frames from that point and only
    restarts it (seeking) when the requested time jumps backwards or far ahead. This keeps
    playback smooth without linking any codec libraries into the DAW.
*/
namespace Video
{
    struct Info
    {
        double duration = 0, fps = 25;
        int width = 0, height = 0;
        bool hasAudio = false;
    };

    bool toolsAvailable();
    bool probe (const juce::File&, Info&, juce::String& error);

    /** Evenly spaced thumbnails over the whole file (blocking: call from a background thread). */
    std::vector<juce::Image> thumbnails (const juce::File&, const Info&, int count, int height);

    /** Extracts the sound track to a 24-bit WAV (blocking). */
    bool extractAudio (const juce::File& video, const juce::File& wav, juce::String& error);

    /** Writes `out`: the picture of `video` with `wav` as its sound. The video starts `videoOffset` seconds into the audio. */
    bool muxWithAudio (const juce::File& video, const juce::File& wav, double videoOffset, const juce::File& out, juce::String& error);

    /** Runs a tool and returns its stdout (empty on failure). */
    juce::String run (const juce::StringArray& args, int timeoutMs = 60000, int* exitCode = nullptr);
}

class VideoDecoder final : private juce::Thread
{
public:
    VideoDecoder();
    ~VideoDecoder() override;

    bool open (const juce::File&, int displayWidth, juce::String& error);
    void close();
    bool isOpen() const { return info.width > 0; }
    const Video::Info& getInfo() const { return info; }

    /** Asks for the frame at `seconds` (message thread). */
    void requestTime (double seconds);
    /** The most recent decoded frame and its time (message thread). */
    juce::Image getFrame (double* frameTime = nullptr) const;

    std::function<void()> onNewFrame;   // called on the decoder thread

private:
    void run() override;
    void stopProcess();
    bool startProcess (double at);

    juce::File file;
    Video::Info info;
    int frameW = 0, frameH = 0;

    std::atomic<double> target { 0.0 };
    juce::WaitableEvent wake;

    juce::CriticalSection processLock;
    std::unique_ptr<juce::ChildProcess> process;
    double streamStart = 0;
    juce::int64 framesRead = 0;

    mutable juce::CriticalSection frameLock;
    juce::Image frame;
    double frameTime = -1;
};
