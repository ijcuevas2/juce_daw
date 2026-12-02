#include "Video.h"

namespace Video
{
juce::String run (const juce::StringArray& args, int timeoutMs, int* exitCode)
{
    juce::ChildProcess p;
    if (! p.start (args, juce::ChildProcess::wantStdOut))
    {
        if (exitCode != nullptr) *exitCode = -1;
        return {};
    }
    auto out = p.readAllProcessOutput();
    p.waitForProcessToFinish (timeoutMs);
    if (exitCode != nullptr) *exitCode = (int) p.getExitCode();
    return out;
}

bool toolsAvailable()
{
    static const bool ok = [] {
        int a = -1, b = -1;
        run ({ "ffmpeg", "-version" }, 5000, &a);
        run ({ "ffprobe", "-version" }, 5000, &b);
        return a == 0 && b == 0;
    }();
    return ok;
}

bool probe (const juce::File& f, Info& info, juce::String& error)
{
    info = {};
    if (! f.existsAsFile()) { error = "File not found: " + f.getFullPathName(); return false; }
    if (! toolsAvailable()) { error = "Video needs ffmpeg and ffprobe on the PATH."; return false; }

    int code = -1;
    const auto out = run ({ "ffprobe", "-v", "error", "-show_entries",
                            "stream=codec_type,width,height,avg_frame_rate,r_frame_rate:format=duration",
                            "-of", "default=noprint_wrappers=1", f.getFullPathName() }, 20000, &code);
    if (code != 0) { error = "ffprobe could not read " + f.getFileName(); return false; }

    bool inVideo = false, haveVideo = false;
    auto parseRate = [] (const juce::String& s)
    {
        const double num = s.upToFirstOccurrenceOf ("/", false, false).getDoubleValue();
        const double den = s.contains ("/") ? s.fromFirstOccurrenceOf ("/", false, false).getDoubleValue() : 1.0;
        return den > 0 ? num / den : 0.0;
    };
    for (auto line : juce::StringArray::fromLines (out))
    {
        const auto key = line.upToFirstOccurrenceOf ("=", false, false).trim();
        const auto value = line.fromFirstOccurrenceOf ("=", false, false).trim();
        if (key == "codec_type")
        {
            inVideo = value == "video" && ! haveVideo;
            if (value == "video") haveVideo = true;
            if (value == "audio") info.hasAudio = true;
        }
        else if (inVideo && key == "width")  info.width = value.getIntValue();
        else if (inVideo && key == "height") info.height = value.getIntValue();
        else if (inVideo && key == "avg_frame_rate" && parseRate (value) > 0) info.fps = parseRate (value);
        else if (inVideo && key == "r_frame_rate" && info.fps <= 0) info.fps = parseRate (value);
        else if (key == "duration" && value.getDoubleValue() > 0) info.duration = value.getDoubleValue();
    }
    if (info.width <= 0 || info.height <= 0) { error = f.getFileName() + " has no video stream."; return false; }
    if (info.fps <= 0 || info.fps > 240) info.fps = 25;
    return true;
}

std::vector<juce::Image> thumbnails (const juce::File& f, const Info& info, int count, int height)
{
    std::vector<juce::Image> result;
    if (info.width <= 0 || info.duration <= 0 || count <= 0) return result;
    const int w = juce::jmax (2, (int) std::lround (height * (double) info.width / info.height / 2.0) * 2);
    const int h = juce::jmax (2, height / 2 * 2);

    juce::ChildProcess p;
    if (! p.start (juce::StringArray { "ffmpeg", "-v", "quiet", "-i", f.getFullPathName(), "-an",
                                       "-vf", "fps=" + juce::String (count / info.duration, 6) + ",scale=" + juce::String (w) + ":" + juce::String (h),
                                       "-frames:v", juce::String (count), "-f", "rawvideo", "-pix_fmt", "bgra", "-" },
                   juce::ChildProcess::wantStdOut))
        return result;

    juce::HeapBlock<juce::uint8> buf ((size_t) (w * h * 4));
    for (int i = 0; i < count; ++i)
    {
        int got = 0;
        while (got < w * h * 4)
        {
            const int n = p.readProcessOutput (buf + got, w * h * 4 - got);
            if (n <= 0) break;
            got += n;
        }
        if (got < w * h * 4) break;
        juce::Image img (juce::Image::ARGB, w, h, false);
        juce::Image::BitmapData bd (img, juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < h; ++y)
            std::memcpy (bd.getLinePointer (y), buf + (size_t) y * (size_t) w * 4, (size_t) w * 4);
        result.push_back (img);
    }
    p.kill();
    return result;
}

bool extractAudio (const juce::File& video, const juce::File& wav, juce::String& error)
{
    int code = -1;
    run ({ "ffmpeg", "-v", "error", "-y", "-i", video.getFullPathName(), "-vn", "-acodec", "pcm_s24le", wav.getFullPathName() }, 600000, &code);
    if (code != 0 || ! wav.existsAsFile()) { error = "ffmpeg could not extract the audio of " + video.getFileName(); return false; }
    return true;
}

bool muxWithAudio (const juce::File& video, const juce::File& wav, double offset, const juce::File& out, juce::String& error)
{
    juce::StringArray args { "ffmpeg", "-v", "error", "-y" };
    if (offset >= 0)
    {
        // video starts later than the music: delay it, keep the original stream
        args.addArray ({ "-itsoffset", juce::String (offset, 4), "-i", video.getFullPathName(), "-i", wav.getFullPathName(),
                         "-map", "0:v:0", "-map", "1:a:0", "-c:v", "copy" });
    }
    else
    {
        // music starts inside the video: trim the head of the picture (re-encoded for an exact cut)
        args.addArray ({ "-ss", juce::String (-offset, 4), "-i", video.getFullPathName(), "-i", wav.getFullPathName(),
                         "-map", "0:v:0", "-map", "1:a:0", "-c:v", "libx264", "-crf", "18", "-preset", "veryfast", "-pix_fmt", "yuv420p" });
    }
    args.addArray ({ "-c:a", "aac", "-b:a", "256k", "-shortest", out.getFullPathName() });
    int code = -1;
    run (args, 3600000, &code);
    if (code != 0 || ! out.existsAsFile()) { error = "ffmpeg could not write " + out.getFileName(); return false; }
    return true;
}
}

//==============================================================================
VideoDecoder::VideoDecoder() : juce::Thread ("Video decoder") {}
VideoDecoder::~VideoDecoder() { close(); }

bool VideoDecoder::open (const juce::File& f, int displayWidth, juce::String& error)
{
    close();
    Video::Info i;
    if (! Video::probe (f, i, error)) return false;
    file = f;
    info = i;
    frameW = juce::jmin (info.width, displayWidth) / 2 * 2;
    frameH = juce::jmax (2, (int) std::lround (frameW * (double) info.height / info.width / 2.0) * 2);
    target = 0.0;
    startThread();
    wake.signal();
    return true;
}

void VideoDecoder::close()
{
    signalThreadShouldExit();
    wake.signal();
    {
        // unblock a pending read; the decoder thread owns (and destroys) the process
        const juce::ScopedLock sl (processLock);
        if (process != nullptr) process->kill();
    }
    stopThread (3000);
    stopProcess();
    info = {};
    const juce::ScopedLock sl (frameLock);
    frame = {};
    frameTime = -1;
}

void VideoDecoder::requestTime (double seconds)
{
    seconds = juce::jlimit (0.0, juce::jmax (0.0, info.duration - 0.5 / info.fps), seconds);
    if (std::abs (seconds - target.load()) < 0.25 / info.fps) return;
    target = seconds;
    wake.signal();
}

juce::Image VideoDecoder::getFrame (double* t) const
{
    const juce::ScopedLock sl (frameLock);
    if (t != nullptr) *t = frameTime;
    return frame;
}

void VideoDecoder::stopProcess()
{
    const juce::ScopedLock sl (processLock);
    if (process != nullptr) process->kill();
    process.reset();
}

bool VideoDecoder::startProcess (double at)
{
    stopProcess();
    auto p = std::make_unique<juce::ChildProcess>();
    if (! p->start (juce::StringArray { "ffmpeg", "-v", "quiet", "-ss", juce::String (at, 4), "-i", file.getFullPathName(), "-an",
                                        "-vf", "scale=" + juce::String (frameW) + ":" + juce::String (frameH),
                                        "-f", "rawvideo", "-pix_fmt", "bgra", "-" },
                    juce::ChildProcess::wantStdOut))
        return false;
    const juce::ScopedLock sl (processLock);
    process = std::move (p);
    streamStart = at;
    framesRead = 0;
    return true;
}

void VideoDecoder::run()
{
    const size_t frameBytes = (size_t) frameW * (size_t) frameH * 4;
    juce::HeapBlock<juce::uint8> buf (frameBytes);
    const double frameDur = 1.0 / info.fps;

    while (! threadShouldExit())
    {
        const double want = target.load();
        const double next = streamStart + (double) framesRead * frameDur;   // time of the next frame in the stream
        const bool haveStream = process != nullptr;

        if (! haveStream || want < next - frameDur * 1.5 || want > next + 2.0)
        {
            if (! startProcess (want)) { wake.wait (200); continue; }
        }
        else if (want < next - frameDur * 0.5)
        {
            wake.wait (100);   // already showing the wanted frame; wait for the playhead to move
            continue;
        }

        // read one frame
        size_t got = 0;
        while (got < frameBytes && ! threadShouldExit())
        {
            juce::ChildProcess* p = nullptr;
            { const juce::ScopedLock sl (processLock); p = process.get(); }
            if (p == nullptr) break;
            const int n = p->readProcessOutput (buf + got, (int) (frameBytes - got));
            if (n <= 0) break;
            got += (size_t) n;
        }
        if (threadShouldExit()) break;
        if (got < frameBytes)
        {
            // end of file (or the process was replaced): stop streaming until the next seek
            stopProcess();
            wake.wait (100);
            continue;
        }

        const double t = streamStart + (double) framesRead * frameDur;
        ++framesRead;
        if (t + frameDur < target.load() - 1.0e-6) continue;   // catching up: skip drawing this one

        juce::Image img (juce::Image::ARGB, frameW, frameH, false);
        {
            juce::Image::BitmapData bd (img, juce::Image::BitmapData::writeOnly);
            for (int y = 0; y < frameH; ++y)
                std::memcpy (bd.getLinePointer (y), buf + (size_t) y * (size_t) frameW * 4, (size_t) frameW * 4);
        }
        {
            const juce::ScopedLock sl (frameLock);
            frame = img;
            frameTime = t;
        }
        if (onNewFrame) onNewFrame();
    }
    stopProcess();
}
