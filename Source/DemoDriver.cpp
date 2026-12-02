#include "DemoDriver.h"
#include <cstdio>
#include <csignal>

//==============================================================================
/** Pipes raw BGRA frames into an ffmpeg (libx264) process on a background thread. */
class DemoDriver::FrameWriter final : public juce::Thread
{
public:
    FrameWriter (const juce::File& video, int w, int h) : juce::Thread ("Demo encoder"), width (w), height (h)
    {
       #if JUCE_LINUX || JUCE_MAC
        std::signal (SIGPIPE, SIG_IGN);
        const auto cmd = "ffmpeg -loglevel error -y -f rawvideo -pix_fmt bgra -s " + juce::String (w) + "x" + juce::String (h)
                       + " -r " + juce::String (fps) + " -i - -c:v libx264 -preset medium -crf 18 -pix_fmt yuv420p "
                       + video.getFullPathName().quoted();
        pipe = popen (cmd.toRawUTF8(), "w");
       #endif
        startThread();
    }

    ~FrameWriter() override { finishAndWait(); }

    bool isOk() const { return pipe != nullptr && ! failed; }

    void push (const juce::Image& img)
    {
        { const juce::ScopedLock sl (lock); queue.push_back (img); }
        event.signal();
    }

    int pending() const { const juce::ScopedLock sl (lock); return (int) queue.size(); }

    void finishAndWait()
    {
        done = true;
        event.signal();
        stopThread (-1);   // run() drains the queue before returning
       #if JUCE_LINUX || JUCE_MAC
        if (pipe != nullptr) { if (pclose (pipe) != 0) failed = true; pipe = nullptr; }
       #endif
    }

private:
    void run() override
    {
        for (;;)
        {
            juce::Image img;
            {
                const juce::ScopedLock sl (lock);
                if (! queue.empty()) { img = queue.front(); queue.pop_front(); }
            }
            if (img.isNull())
            {
                if (done) return;
                event.wait (50);
                continue;
            }
            if (pipe == nullptr || failed) continue;
            const juce::Image::BitmapData data (img, juce::Image::BitmapData::readOnly);
            for (int y = 0; y < height && ! failed; ++y)
                if (fwrite (data.getLinePointer (y), 4, (size_t) width, pipe) != (size_t) width) failed = true;
        }
    }

    const int width, height;
    FILE* pipe = nullptr;
    std::atomic<bool> done { false }, failed { false };
    juce::CriticalSection lock;
    std::deque<juce::Image> queue;
    juce::WaitableEvent event;
};

//==============================================================================
/** Stands in for the sound card so the engine can be prepared at the recording format. */
class DemoDriver::FakeDevice final : public juce::AudioIODevice
{
public:
    FakeDevice() : juce::AudioIODevice ("Demo recorder", "Demo") {}
    juce::StringArray getOutputChannelNames() override        { return { "Left", "Right" }; }
    juce::StringArray getInputChannelNames() override         { return {}; }
    juce::Array<double> getAvailableSampleRates() override    { return { sampleRate }; }
    juce::Array<int> getAvailableBufferSizes() override       { return { blockSize }; }
    int getDefaultBufferSize() override                       { return blockSize; }
    juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override                                     {}
    bool isOpen() override                                    { return true; }
    void start (juce::AudioIODeviceCallback*) override        {}
    void stop() override                                      {}
    bool isPlaying() override                                 { return true; }
    juce::String getLastError() override                     { return {}; }
    int getCurrentBufferSizeSamples() override                { return blockSize; }
    double getCurrentSampleRate() override                    { return sampleRate; }
    int getCurrentBitDepth() override                         { return 32; }
    juce::BigInteger getActiveOutputChannels() const override { return juce::BigInteger (3); }
    juce::BigInteger getActiveInputChannels() const override  { return {}; }
    int getOutputLatencyInSamples() override                  { return 0; }
    int getInputLatencyInSamples() override                   { return 0; }
};

//==============================================================================
DemoDriver::DemoDriver (juce::Component& w, MainComponent& m, const juce::File& out, Mode md)
    : window (w), main (m), daw (m.getDaw()), output (out)
{
    mode = md;
    if (mode == Mode::TutorialScript)
    {
        buildTutorialScript();
        steps.clear();
        juce::String text;
        for (auto& l : narrationLines) text << l.replace ("\n", " ") << "\n";
        const bool ok = output.replaceWithText (text);
        std::cout << (ok ? "Narration script written to " + output.getFullPathName() : juce::String ("Could not write the script"))
                  << " (" << (int) narrationLines.size() << " lines)" << std::endl;
        finished = true;
        juce::MessageManager::callAsync ([this, ok] { if (onFinished) onFinished (ok); });
        return;
    }

    width = window.getWidth() & ~1;
    height = window.getHeight() & ~1;
    output.getParentDirectory().createDirectory();
    videoFile = output.getSiblingFile (output.getFileNameWithoutExtension() + "-video.mp4");
    audioFile = output.getSiblingFile (output.getFileNameWithoutExtension() + "-audio.wav");

    // detach the engine from the sound card: the recorder pulls audio frame by frame
    auto& engine = *daw.engine;
    engine.deviceManager.removeAudioCallback (&engine);
    device = std::make_unique<FakeDevice>();
    engine.audioDeviceAboutToStart (device.get());

    audioFile.deleteFile();
    if (auto stream = audioFile.createOutputStream())
    {
        juce::WavAudioFormat fmt;
        std::unique_ptr<juce::OutputStream> os (stream.release());
        wav = fmt.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (sampleRate)
                                                                       .withNumChannels (2)
                                                                       .withBitsPerSample (24));
    }

    writer = std::make_unique<FrameWriter> (videoFile, width, height);
    if (mode == Mode::Tutorial)
    {
        motionScale = 1.7f;
        buildTutorialScript();
        loadNarration();
    }
    else buildScript();
    startTimer (1000 / fps);
}

DemoDriver::~DemoDriver()
{
    stopTimer();
    if (writer == nullptr) return;
    writer.reset();
    wav.reset();
}

//==============================================================================
void DemoDriver::timerCallback()
{
    if (finished) return;

    // keep the encoder from falling too far behind
    while (writer->pending() > 45)
        juce::Thread::sleep (5);

    int guard = 0;
    while (! steps.empty() && guard++ < 500)
    {
        auto& s = steps.front();
        if (! stepStarted)
        {
            stepStarted = true;
            if (s.start) s.start();
        }
        if (! s.tick || s.tick())
        {
            steps.pop_front();
            stepStarted = false;
            continue;
        }
        break;
    }

    renderAudioFrame();
    writer->push (composeFrame());
    ++frameCount;
    ++overlay.captionAge;
    ++overlay.chapterAge;
    ++overlay.badgeAge;
    if (overlay.highlightFrames > 0) --overlay.highlightFrames;
    if (overlay.ripple > 0) overlay.ripple += 1.0f;
    if (overlay.ripple > 14) overlay.ripple = 0;

    static const int maxFrames = juce::SystemStats::getEnvironmentVariable ("JUCEDAW_DEMO_MAXFRAMES", "0").getIntValue();
    if (maxFrames > 0 && frameCount >= maxFrames) steps.clear();

    if (steps.empty())
        finish (true);
}

void DemoDriver::renderAudioFrame()
{
    auto& engine = *daw.engine;
    juce::AudioIODeviceCallbackContext ctx {};
    for (int offset = 0; offset < samplesPerFrame; offset += blockSize)
    {
        float* outs[2] = { audioFrame.getWritePointer (0, offset), audioFrame.getWritePointer (1, offset) };
        engine.audioDeviceIOCallbackWithContext (nullptr, 0, outs, 2, blockSize, ctx);
    }
    if (mode == Mode::Tutorial)
    {
        // duck the music under the narrator, then mix the voice in
        const bool talking = activeNarration != nullptr && narrationPos < activeNarration->getNumSamples();
        const float target = talking ? 0.3f : 1.0f;
        for (int i = 0; i < samplesPerFrame; ++i)
        {
            duck += (target - duck) * 0.0004f;
            float v = 0.0f;
            if (talking && narrationPos < activeNarration->getNumSamples())
                v = activeNarration->getSample (0, narrationPos++) * 0.72f;
            for (int ch = 0; ch < 2; ++ch)
                audioFrame.setSample (ch, i, audioFrame.getSample (ch, i) * duck + v);
        }
    }
    if (wav != nullptr) wav->writeFromAudioSampleBuffer (audioFrame, 0, samplesPerFrame);
}

void DemoDriver::finish (bool ok)
{
    finished = true;
    stopTimer();
    writer->finishAndWait();
    ok = videoFile.existsAsFile() && videoFile.getSize() > 0;
    wav.reset();

    // what got built (a quick check that every click landed)
    for (auto& t : daw.project->tracks)
    {
        int notes = 0;
        for (auto& c : t->clips) notes += (int) c->notes.size();
        std::cout << "  " << t->name << ": " << (int) t->clips.size() << " clips, " << notes << " notes" << std::endl;
    }

    // keep the song that was built, so it can be reopened or rendered (JuceDAW --export)
    daw.project->saveTo (output.withFileExtension (".jdaw"));

    if (ok)
    {
        juce::ChildProcess mux;
        juce::StringArray args { "ffmpeg", "-loglevel", "error", "-y", "-i", videoFile.getFullPathName(), "-i", audioFile.getFullPathName() };
        const auto srt = output.withFileExtension (".srt");
        if (mode == Mode::Tutorial)
        {
            writeSubtitles (srt);
            args.addArray ({ "-i", srt.getFullPathName(), "-map", "0:v", "-map", "1:a", "-map", "2:s", "-c:s", "mov_text",
                             "-metadata:s:s:0", "language=eng", "-metadata:s:a:0", "language=eng" });
        }
        args.addArray ({ "-c:v", "copy", "-c:a", "aac", "-b:a", "256k", "-movflags", "+faststart", "-shortest", output.getFullPathName() });
        ok = mux.start (args) && mux.waitForProcessToFinish (300000) && mux.getExitCode() == 0 && output.existsAsFile();
        if (ok) { videoFile.deleteFile(); audioFile.deleteFile(); }
    }
    std::cout << (ok ? (mode == Mode::Tutorial ? "Tutorial written to " : "Demo written to ") + output.getFullPathName() : juce::String ("Demo recording failed"))
              << " (" << frameCount << " frames, " << juce::String ((double) frameCount / fps, 1) << " s)" << std::endl;
    if (onFinished) onFinished (ok);
}

//==============================================================================
// frames
//==============================================================================
juce::Image DemoDriver::composeFrame()
{
    juce::Image frame (juce::Image::ARGB, width, height, true, juce::SoftwareImageType());
    juce::Graphics g (frame);
    g.fillAll (juce::Colours::black);
    window.paintEntireComponent (g, true);

    auto& desk = juce::Desktop::getInstance();
    const auto origin = window.getScreenPosition();
    for (int i = 0; i < desk.getNumComponents(); ++i)
        if (auto* c = desk.getComponent (i); c != nullptr && c != &window && c->isVisible())
        {
            juce::Graphics::ScopedSaveState s (g);
            g.setOrigin (c->getScreenPosition() - origin);
            g.reduceClipRegion (c->getLocalBounds());
            c->paintEntireComponent (g, false);
        }

    drawOverlay (g);
    return frame;
}

void DemoDriver::drawOverlay (juce::Graphics& g)
{
    const auto accent = juce::Colour (0xff4fa3f7);
    const float w = (float) width, h = (float) height;

    if (overlay.highlightFrames > 0 && ! overlay.highlight.isEmpty())
    {
        const float pulse = 0.55f + 0.45f * std::sin ((float) frameCount * 0.35f);
        g.setColour (juce::Colour (0xffffc14d).withAlpha (pulse));
        g.drawRoundedRectangle (overlay.highlight.expanded (5.0f), 7.0f, 3.0f);
    }

    if (overlay.caption.isNotEmpty() && overlay.chapterAge >= overlay.chapterFrames)
    {
        const float a = juce::jmin (1.0f, (float) overlay.captionAge / 8.0f);
        const juce::Font font (juce::FontOptions (27.0f, juce::Font::bold));
        const float tw = juce::GlyphArrangement::getStringWidth (font, overlay.caption);
        const float bw = juce::jmin (w - 80.0f, tw + 64.0f), bh = 60.0f;
        const float y = overlay.captionTop ? 84.0f + 8.0f * (1.0f - a) : h - 112.0f + 8.0f * (1.0f - a);
        const juce::Rectangle<float> box ((w - bw) * 0.5f, y, bw, bh);
        g.setColour (juce::Colours::black.withAlpha (0.82f * a));
        g.fillRoundedRectangle (box, 14.0f);
        g.setColour (accent.withAlpha (a));
        g.fillRoundedRectangle (box.withWidth (7.0f).reduced (0, 12.0f), 3.0f);
        g.setColour (juce::Colours::white.withAlpha (a));
        g.setFont (font);
        g.drawFittedText (overlay.caption, box.reduced (28.0f, 4.0f).toNearestInt(), juce::Justification::centred, 1);
    }

    if (overlay.stepLabel.isNotEmpty() && overlay.chapterAge >= overlay.chapterFrames)
    {
        // persistent "where are we" label, top left of the arrangement
        const juce::Font font (juce::FontOptions (22.0f, juce::Font::bold));
        const float tw = juce::GlyphArrangement::getStringWidth (font, overlay.stepLabel);
        const juce::Rectangle<float> box (w - tw - 70.0f, 166.0f, tw + 40.0f, 40.0f);
        g.setColour (accent.withAlpha (0.92f));
        g.fillRoundedRectangle (box, 9.0f);
        g.setColour (juce::Colours::white);
        g.setFont (font);
        g.drawText (overlay.stepLabel, box, juce::Justification::centred);
    }

    if (subtitleText.isNotEmpty() && frameCount < subtitleEnd && overlay.chapterAge >= overlay.chapterFrames)
    {
        // subtitles: up to three centred lines at the bottom, word-wrapped
        const juce::Font font (juce::FontOptions (33.0f, juce::Font::bold));
        juce::StringArray lines;
        juce::String line;
        for (auto& word : juce::StringArray::fromTokens (subtitleText, " ", {}))
        {
            const auto candidate = line.isEmpty() ? word : line + " " + word;
            if (juce::GlyphArrangement::getStringWidth (font, candidate) > w * 0.62f && line.isNotEmpty()) { lines.add (line); line = word; }
            else line = candidate;
        }
        if (line.isNotEmpty()) lines.add (line);
        float maxW = 0;
        for (auto& l : lines) maxW = juce::jmax (maxW, juce::GlyphArrangement::getStringWidth (font, l));
        const float lh = 43.0f, bh = lh * (float) lines.size() + 22.0f, bw = maxW + 56.0f;
        const juce::Rectangle<float> box ((w - bw) * 0.5f, h - bh - 30.0f, bw, bh);
        g.setColour (juce::Colours::black.withAlpha (0.8f));
        g.fillRoundedRectangle (box, 12.0f);
        g.setFont (font);
        for (int i = 0; i < lines.size(); ++i)
        {
            const auto r = juce::Rectangle<float> (box.getX(), box.getY() + 11.0f + lh * (float) i, box.getWidth(), lh);
            g.setColour (juce::Colours::black);
            g.drawText (lines[i], r.translated (2.0f, 2.0f), juce::Justification::centred);
            g.setColour (juce::Colour (0xfffff6d8));
            g.drawText (lines[i], r, juce::Justification::centred);
        }
    }

    if (overlay.chapterAge < overlay.chapterFrames)
    {
        const int age = overlay.chapterAge, left = overlay.chapterFrames - age;
        const float a = juce::jmin (1.0f, juce::jmin ((float) age / 10.0f, (float) left / 10.0f));
        g.setColour (juce::Colour (0xff0b0e14).withAlpha (0.86f * a));
        g.fillAll();
        const float rise = 18.0f * (1.0f - juce::jmin (1.0f, (float) age / 18.0f));
        g.setColour (accent.withAlpha (a));
        g.fillRoundedRectangle (w * 0.5f - 60.0f, h * 0.36f + rise, 120.0f, 6.0f, 3.0f);
        g.setColour (juce::Colours::white.withAlpha (a));
        g.setFont (juce::FontOptions (88.0f, juce::Font::bold));
        g.drawText (overlay.chapterTitle, juce::Rectangle<float> (0, h * 0.38f + rise, w, 110.0f), juce::Justification::centred);
        g.setColour (juce::Colour (0xffc9d3e0).withAlpha (a));
        g.setFont (juce::FontOptions (32.0f));
        g.drawFittedText (overlay.chapterSub, juce::Rectangle<float> (w * 0.1f, h * 0.38f + 120.0f + rise, w * 0.8f, 220.0f).toNearestInt(),
                          juce::Justification::centredTop, 6, 1.0f);
    }

    if (overlay.badge.isNotEmpty() && overlay.badgeAge < 40)
    {
        const float a = juce::jmin (1.0f, (float) (40 - overlay.badgeAge) / 10.0f);
        const juce::Font font (juce::FontOptions (30.0f, juce::Font::bold));
        const float tw = juce::GlyphArrangement::getStringWidth (font, overlay.badge);
        const juce::Rectangle<float> box (w - tw - 90.0f, 96.0f, tw + 48.0f, 58.0f);
        g.setColour (juce::Colour (0xff1c2330).withAlpha (0.92f * a));
        g.fillRoundedRectangle (box, 10.0f);
        g.setColour (accent.withAlpha (a));
        g.drawRoundedRectangle (box, 10.0f, 2.0f);
        g.setColour (juce::Colours::white.withAlpha (a));
        g.setFont (font);
        g.drawText (overlay.badge, box, juce::Justification::centred);
    }

    if (overlay.ripple > 0)
    {
        const float r = 8.0f + overlay.ripple * 2.6f;
        g.setColour (juce::Colour (0xffffc14d).withAlpha (juce::jmax (0.0f, 0.9f - overlay.ripple / 14.0f)));
        g.drawEllipse (juce::Rectangle<float> (r * 2, r * 2).withCentre (overlay.ripplePos), 3.0f);
    }

    // cursor (hidden behind full-screen title cards)
    if (overlay.chapterAge >= overlay.chapterFrames)
    {
        juce::Path arrow;
        arrow.startNewSubPath (0, 0);
        arrow.lineTo (0, 25); arrow.lineTo (6, 19.5f); arrow.lineTo (10.5f, 29.5f); arrow.lineTo (14.5f, 27.5f);
        arrow.lineTo (10, 18); arrow.lineTo (18, 18); arrow.closeSubPath();
        arrow.applyTransform (juce::AffineTransform::translation (cursor));
        g.setColour (juce::Colours::black.withAlpha (0.35f));
        g.fillPath (arrow, juce::AffineTransform::translation (2.0f, 2.5f));
        g.setColour (buttonDown ? juce::Colour (0xffffe2a8) : juce::Colours::white);
        g.fillPath (arrow);
        g.setColour (juce::Colours::black);
        g.strokePath (arrow, juce::PathStrokeType (1.6f));
    }
}

//==============================================================================
// event injection
//==============================================================================
juce::ComponentPeer* DemoDriver::peerAt (juce::Point<float> wp, juce::Point<float>& inPeer) const
{
    const auto screen = wp + window.getScreenPosition().toFloat();
    auto& desk = juce::Desktop::getInstance();
    for (int i = desk.getNumComponents(); --i >= 0;)
        if (auto* c = desk.getComponent (i); c != nullptr && c != &window && c->isVisible() && c->getPeer() != nullptr
                                               && dynamic_cast<juce::TooltipWindow*> (c) == nullptr
                                               && c->getScreenBounds().toFloat().contains (screen))
        {
            inPeer = screen - c->getScreenPosition().toFloat();
            return c->getPeer();
        }
    inPeer = wp;
    return window.getPeer();
}

void DemoDriver::sendMouse (juce::Point<float> wp, bool down, bool)
{
    juce::ComponentPeer* peer = nullptr;
    juce::Point<float> local;

    if (buttonDown && pressedPeer != nullptr && juce::ComponentPeer::isValidPeer (pressedPeer))
    {
        peer = pressedPeer;
        local = wp - pressedPeerOrigin;
    }
    else
    {
        peer = peerAt (wp, local);
        if (down)
        {
            pressedPeer = peer;
            pressedPeerOrigin = wp - local;
        }
        // keep the (virtual) system pointer in step so hover tracking, popup menus and
        // tooltips see the same position; not while a button is held, because the
        // display server would report the motion without the button
        juce::Desktop::getInstance().getMainMouseSource().setScreenPosition (wp + window.getScreenPosition().toFloat());
    }
    if (peer == nullptr) return;

    auto mods = heldMods.withoutMouseButtons();
    if (down) mods = mods.withFlags (rightButton ? juce::ModifierKeys::rightButtonModifier : juce::ModifierKeys::leftButtonModifier);
    juce::ModifierKeys::currentModifiers = mods;
    static juce::int64 lastTime = 0;
    const auto t = juce::jmax (lastTime + 1, juce::Time::currentTimeMillis());
    lastTime = t;
    peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, local, mods,
                            juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation, t);
}

void DemoDriver::sendKey (const juce::KeyPress& k)
{
    auto* peer = window.getPeer();
    if (peer == nullptr) return;
    // like a real window, keys go to the focused component; if nothing inside the app has
    // focus yet, give it to the main component (which owns the shortcut table)
    auto* focused = juce::Component::getCurrentlyFocusedComponent();
    if (focused == nullptr || ! window.isParentOf (focused))
        main.grabKeyboardFocus();
    juce::ModifierKeys::currentModifiers = k.getModifiers();
    peer->handleKeyPress (k);
    juce::ModifierKeys::currentModifiers = heldMods;
}

//==============================================================================
// step builders
//==============================================================================
void DemoDriver::add (std::function<void()> start, std::function<bool()> tick)
{
    steps.push_back ({ std::move (start), std::move (tick) });
}

void DemoDriver::wait (int frames)
{
    auto n = std::make_shared<int> (0);
    add ([n, frames] { *n = frames; }, [n] { return --(*n) <= 0; });
}

void DemoDriver::waitUntil (std::function<bool()> condition, int maxFrames)
{
    auto n = std::make_shared<int> (0);
    add ([n] { *n = 0; }, [n, condition, maxFrames]
    {
        if (condition()) return true;
        if (++(*n) >= maxFrames) { std::cout << "demo: waitUntil timed out" << std::endl; return true; }
        return false;
    });
}

static float ease (float t) { return t * t * (3.0f - 2.0f * t); }

void DemoDriver::moveTo (Target target, int frames)
{
    frames = juce::roundToInt ((float) frames * motionScale);
    struct S { juce::Point<float> from, to; int k = 0; };
    auto s = std::make_shared<S>();
    add ([this, s, target] { s->from = cursor; s->to = target(); s->k = 0; },
         [this, s, frames]
         {
             const float t = ease (juce::jmin (1.0f, (float) ++s->k / (float) juce::jmax (1, frames)));
             cursor = s->from + (s->to - s->from) * t;
             sendMouse (cursor, buttonDown);
             return s->k >= frames;
         });
}

void DemoDriver::dragTo (Target target, int frames, std::function<float (float)> yShape)
{
    struct S { juce::Point<float> from, to; int k = 0; };
    auto s = std::make_shared<S>();
    add ([this, s, target] { s->from = cursor; s->to = target(); s->k = 0; },
         [this, s, frames, yShape]
         {
             const float lin = juce::jmin (1.0f, (float) ++s->k / (float) juce::jmax (1, frames));
             const float tx = yShape ? lin : ease (lin);
             const float ty = yShape ? yShape (lin) : ease (lin);
             cursor = { s->from.x + (s->to.x - s->from.x) * tx, s->from.y + (s->to.y - s->from.y) * ty };
             sendMouse (cursor, true);
             return s->k >= frames;
         });
}

void DemoDriver::press (bool right)
{
    run ([this, right]
    {
        rightButton = right;
        sendMouse (cursor, true);
        buttonDown = true;
        overlay.ripple = 1.0f;
        overlay.ripplePos = cursor;
    });
}

void DemoDriver::release()
{
    run ([this]
    {
        sendMouse (cursor, false);
        buttonDown = false;
        rightButton = false;
        pressedPeer = nullptr;
        juce::ModifierKeys::currentModifiers = heldMods;
    });
}

void DemoDriver::click (Target t, int moveFrames)
{
    moveTo (std::move (t), moveFrames);
    wait (2);
    press();
    wait (2);
    release();
    wait (5);
}

void DemoDriver::doubleClick (Target t, int moveFrames)
{
    moveTo (std::move (t), moveFrames);
    wait (2);
    press(); wait (1); release(); wait (2);
    press(); wait (1); release();
    wait (8);
}

void DemoDriver::key (const juce::KeyPress& k, const juce::String& badge)
{
    run ([this, k, badge]
    {
        sendKey (k);
        if (badge.isNotEmpty()) { overlay.badge = badge; overlay.badgeAge = 0; }
    });
}

void DemoDriver::typeText (const juce::String& text, int charsPerFrame)
{
    auto i = std::make_shared<int> (0);
    add ([i] { *i = 0; }, [this, i, text, charsPerFrame]
    {
        for (int n = 0; n < charsPerFrame && *i < text.length(); ++n, ++*i)
        {
            const auto ch = text[*i];
            if (ch == '\n') sendKey (juce::KeyPress (juce::KeyPress::returnKey));
            else            sendKey (juce::KeyPress ((int) ch, {}, ch));
        }
        return *i >= text.length();
    });
}

void DemoDriver::caption (const juce::String& text, bool top)
{
    run ([this, text, top]
    {
        overlay.caption = text;
        overlay.captionAge = 0;
        overlay.captionTop = top;
    });
}

void DemoDriver::chapter (const juce::String& title, const juce::String& sub, int frames)
{
    run ([this, title, sub, frames]
    {
        overlay.chapterTitle = title;
        overlay.chapterSub = sub;
        overlay.chapterFrames = frames;
        overlay.chapterAge = 0;
    });
    wait (frames);
}

void DemoDriver::highlight (std::function<juce::Rectangle<float>()> area, int frames)
{
    run ([this, area, frames] { overlay.highlight = area(); overlay.highlightFrames = frames; });
}

void DemoDriver::pickFromMenu (const juce::String& item, int moveFrames)
{
    waitUntil ([this, item] { return findMenuItem (item) != nullptr; }, 60);
    wait (6);
    moveTo ([this, item]
    {
        if (auto* c = findMenuItem (item))
            return toWindow (*c, c->getLocalBounds().toFloat().getCentre().withX (juce::jmin (60.0f, c->getWidth() * 0.5f)));
        std::cout << "demo: menu item not found: " << item << std::endl;
        return cursor;
    }, moveFrames);
    wait (5);
    press(); wait (2); release();
    wait (6);
}

void DemoDriver::smoothScroll (std::function<juce::Viewport*()> vp, juce::Point<int> target, int frames)
{
    struct S { juce::Point<int> from; int k = 0; };
    auto s = std::make_shared<S>();
    add ([s, vp] { if (auto* v = vp()) s->from = v->getViewPosition(); s->k = 0; },
         [s, vp, target, frames]
         {
             const float t = ease (juce::jmin (1.0f, (float) ++s->k / (float) frames));
             if (auto* v = vp())
                 v->setViewPosition (s->from + ((target - s->from).toFloat() * t).roundToInt());
             return s->k >= frames;
         });
}

//==============================================================================
// finders
//==============================================================================
template <class T>
T* DemoDriver::find (std::function<bool (T&)> pred) const
{
    std::function<T* (juce::Component&)> visit = [&] (juce::Component& c) -> T*
    {
        if (! c.isVisible()) return nullptr;
        if (auto* t = dynamic_cast<T*> (&c))
            if (pred (*t)) return t;
        for (int i = c.getNumChildComponents(); --i >= 0;)
            if (auto* r = visit (*c.getChildComponent (i))) return r;
        return nullptr;
    };
    return visit (window);
}

juce::Component* DemoDriver::findMenuItem (const juce::String& text) const
{
    std::function<juce::Component* (juce::Component&)> visit = [&] (juce::Component& c) -> juce::Component*
    {
        if (! c.isVisible()) return nullptr;
        if (c.getNumChildComponents() == 0)
            if (auto* h = c.getAccessibilityHandler())
                if (h->getTitle() == text) return &c;
        for (int i = 0; i < c.getNumChildComponents(); ++i)
            if (auto* r = visit (*c.getChildComponent (i))) return r;
        return nullptr;
    };
    auto& desk = juce::Desktop::getInstance();
    for (int i = desk.getNumComponents(); --i >= 0;)
        if (auto* c = desk.getComponent (i); c != nullptr && c != &window && c->isVisible())
            if (auto* r = visit (*c)) return r;
    return nullptr;
}

juce::Button* DemoDriver::findButton (const juce::String& text) const
{
    return find<juce::Button> ([&] (juce::Button& b) { return b.getButtonText() == text; });
}

juce::Button* DemoDriver::findTab (const juce::String& name) const
{
    return find<juce::TabBarButton> ([&] (juce::TabBarButton& b) { return b.getButtonText() == name; });
}

juce::ComboBox* DemoDriver::findComboWithItem (const juce::String& itemText) const
{
    return find<juce::ComboBox> ([&] (juce::ComboBox& c)
    {
        for (int i = 0; i < c.getNumItems(); ++i)
            if (c.getItemText (i) == itemText) return true;
        return false;
    });
}

juce::Slider* DemoDriver::findKnob (const juce::String& label) const
{
    juce::Slider* result = nullptr;
    find<ParamKnob> ([&] (ParamKnob& k)
    {
        bool match = false;
        juce::Slider* s = nullptr;
        for (auto* child : k.getChildren())
        {
            if (auto* l = dynamic_cast<juce::Label*> (child); l != nullptr && l->getText() == label) match = true;
            if (auto* sl = dynamic_cast<juce::Slider*> (child)) s = sl;
        }
        if (match) result = s;
        return match;
    });
    return result;
}

Track* DemoDriver::trackNamed (const juce::String& name) const
{
    for (auto& t : daw.project->tracks)
        if (t->name == name) return t.get();
    return nullptr;
}

juce::Component* DemoDriver::findTrackHeader (const juce::String& trackName) const
{
    auto* t = trackNamed (trackName);
    if (t == nullptr) return nullptr;
    const auto id = t->id;
    return find<TrackHeader> ([id] (TrackHeader& h) { return h.trackId == id; });
}

juce::Point<float> DemoDriver::toWindow (juce::Component& c, juce::Point<float> p) const
{
    return window.getLocalPoint (&c, p);
}

DemoDriver::Target DemoDriver::centreOf (std::function<juce::Component*()> getter, juce::Point<float> rel) const
{
    return [this, getter, rel]
    {
        if (auto* c = getter())
            return toWindow (*c, { (float) c->getWidth() * rel.x, (float) c->getHeight() * rel.y });
        std::cout << "demo: target component not found" << std::endl;
        return cursor;
    };
}

DemoDriver::Target DemoDriver::lanePoint (const juce::String& track, double beat, float yFrac) const
{
    return [this, track, beat, yFrac]
    {
        auto* av = find<ArrangementView> ([] (ArrangementView&) { return true; });
        auto* t = trackNamed (track);
        if (av == nullptr || t == nullptr) return cursor;
        auto* row = av->findRow (t->id);
        if (row == nullptr) return cursor;
        const float y = yFrac <= 1.0f ? (float) row->y + (float) row->clipH * yFrac
                                      : (float) (row->y + row->clipH) + (float) row->laneH * (yFrac - 1.0f);   // >1 = automation lane
        return toWindow (av->getLanes(), { av->beatToX (beat), y });
    };
}

DemoDriver::Target DemoDriver::notePoint (double beat, int pitch) const
{
    return [this, beat, pitch]
    {
        auto* pr = find<PianoRoll> ([] (PianoRoll&) { return true; });
        if (pr == nullptr) return cursor;
        const float x = pr->beatToX (beat) + (pr->drumMode ? 0.0f : 6.0f);
        const float y = (float) pr->pitchToY (pitch) + (float) pr->rowHeight * 0.5f;
        return toWindow (pr->grid, { x, y });
    };
}

DemoDriver::Target DemoDriver::rulerPoint (double beat) const
{
    return [this, beat]
    {
        auto* av = find<ArrangementView> ([] (ArrangementView&) { return true; });
        auto* ruler = find<TimelineRuler> ([] (TimelineRuler&) { return true; });
        if (av == nullptr || ruler == nullptr) return cursor;
        return toWindow (*ruler, { av->beatToX (beat), (float) ruler->getHeight() - 9.0f });
    };
}

//==============================================================================
// narration
//==============================================================================
void DemoDriver::say (const juce::String& text)
{
    const int index = (int) narrationLines.size();
    narrationLines.push_back (text);
    run ([this, index, text]
    {
        int frames = 0;
        activeNarration = nullptr;
        if (index < (int) narrationClips.size() && narrationClips[(size_t) index].frames > 0)
        {
            activeNarration = &narrationClips[(size_t) index].audio;
            narrationPos = 0;
            frames = narrationClips[(size_t) index].frames;
        }
        else
            frames = (int) std::ceil ((double) juce::StringArray::fromTokens (text, " ", {}).size() / 2.6 * fps) + fps / 2;   // ~156 wpm
        narrationEndFrame = frameCount + frames;
        subtitleText = text;
        subtitleEnd = narrationEndFrame + 12;
        if (! cues.empty() && cues.back().end > frameCount) cues.back().end = frameCount;
        cues.push_back ({ frameCount, subtitleEnd, text });
    });
}

void DemoDriver::waitNarration (int extraFrames)
{
    waitUntil ([this] { return frameCount >= narrationEndFrame; }, 30 * fps);
    if (extraFrames > 0) wait (extraFrames);
}

void DemoDriver::loadNarration()
{
    const auto dir = juce::File (juce::SystemStats::getEnvironmentVariable ("JUCEDAW_NARRATION_DIR", {}));
    narrationClips.resize (narrationLines.size());
    if (! dir.isDirectory()) { std::cout << "tutorial: no narration (set JUCEDAW_NARRATION_DIR); subtitles only" << std::endl; return; }
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    int loaded = 0;
    for (size_t i = 0; i < narrationLines.size(); ++i)
    {
        auto f = dir.getChildFile (juce::String::formatted ("%03d.wav", (int) i));
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
        if (r == nullptr) continue;
        juce::AudioBuffer<float> raw ((int) r->numChannels, (int) r->lengthInSamples);
        r->read (&raw, 0, (int) r->lengthInSamples, 0, true, true);
        // to mono at the recording rate
        const double ratio = r->sampleRate / sampleRate;
        const int outLen = (int) std::ceil (raw.getNumSamples() / ratio);
        auto& clip = narrationClips[i];
        clip.audio.setSize (1, outLen);
        juce::AudioBuffer<float> mono (1, raw.getNumSamples() + 8);
        mono.clear();
        for (int ch = 0; ch < raw.getNumChannels(); ++ch) mono.addFrom (0, 0, raw, ch, 0, raw.getNumSamples(), 1.0f / (float) raw.getNumChannels());
        juce::LagrangeInterpolator interp;
        interp.process (ratio, mono.getReadPointer (0), clip.audio.getWritePointer (0), outLen);
        clip.frames = (int) std::ceil ((double) outLen / samplesPerFrame);
        ++loaded;
    }
    std::cout << "tutorial: " << loaded << " of " << (int) narrationLines.size() << " narration clips loaded" << std::endl;
}

void DemoDriver::writeSubtitles (const juce::File& f) const
{
    auto stamp = [] (juce::int64 frame)
    {
        const juce::int64 ms = frame * 1000 / fps;
        return juce::String::formatted ("%02d:%02d:%02d,%03d", (int) (ms / 3600000), (int) (ms / 60000 % 60), (int) (ms / 1000 % 60), (int) (ms % 1000));
    };
    juce::String srt;
    int n = 1;
    for (auto& c : cues)
        srt << n++ << "\n" << stamp (c.start) << " --> " << stamp (juce::jmin (c.end, frameCount)) << "\n" << c.text << "\n\n";
    f.replaceWithText (srt);
}

//==============================================================================
// the script
//==============================================================================
void DemoDriver::buildScript()
{
    using K = juce::KeyPress;
    const auto ctrl = juce::ModifierKeys::commandModifier;
    const double beatSeconds = 60.0 / 124.0;
    auto framesFor = [beatSeconds] (double beats) { return (int) std::lround (beats * beatSeconds * fps); };

    auto tab = [this] (const juce::String& name) { return centreOf ([this, name] { return (juce::Component*) findTab (name); }); };
    auto button = [this] (const juce::String& text) { return centreOf ([this, text] { return (juce::Component*) findButton (text); }); };
    auto combo = [this] (const juce::String& item) { return centreOf ([this, item] { return (juce::Component*) findComboWithItem (item); }); };
    auto headerName = [this] (std::function<juce::String()> name)
    {
        return centreOf ([this, name] { return findTrackHeader (name()); }, { 0.2f, 0.12f });
    };
    auto headerButton = [this] (const juce::String& track, const juce::String& text)
    {
        return centreOf ([this, track, text]() -> juce::Component*
        {
            if (auto* h = findTrackHeader (track))
                for (auto* c : h->getChildren())
                    if (auto* b = dynamic_cast<juce::Button*> (c); b != nullptr && b->getButtonText() == text) return b;
            return nullptr;
        });
    };
    auto pianoViewport = [this]() -> juce::Viewport*
    {
        auto* pr = find<PianoRoll> ([] (PianoRoll&) { return true; });
        return pr != nullptr ? pr->grid.findParentComponentOfClass<juce::Viewport>() : nullptr;
    };
    auto scrollPianoTo = [this, pianoViewport] (int topPitch)
    {
        smoothScroll (pianoViewport, {}, 1);   // keep x
        run ([this, pianoViewport, topPitch]
        {
            if (auto* pr = find<PianoRoll> ([] (PianoRoll&) { return true; }))
                if (auto* vp = pianoViewport())
                    vp->setViewPosition (0, pr->pitchToY (topPitch));
        });
        wait (6);
    };
    auto devicesViewport = [this]() -> juce::Viewport*
    {
        auto* t = find<juce::ToggleButton> ([] (juce::ToggleButton& b) { return b.getButtonText() == "Arpeggiator"; });
        return t != nullptr ? t->findParentComponentOfClass<juce::Viewport>() : nullptr;
    };
    auto toggle = [this] (const juce::String& text)
    {
        return centreOf ([this, text] { return (juce::Component*) find<juce::ToggleButton> ([text] (juce::ToggleButton& b) { return b.getButtonText() == text; }); },
                         { 0.12f, 0.5f });
    };
    auto preset = [this, button] (const juce::String& name)
    {
        click (button ("Presets..."));
        waitUntil ([this] { return findMenuItem ("Factory") != nullptr; }, 60);
        wait (4);
        moveTo ([this] { auto* c = findMenuItem ("Factory"); return c != nullptr ? toWindow (*c, c->getLocalBounds().toFloat().getCentre()) : cursor; }, 10);
        pickFromMenu (name, 14);
    };
    auto drawNote = [this] (double beat, int pitch, int moveFrames = 5)
    {
        moveTo (notePoint (beat, pitch), moveFrames);
        press(); wait (1); release(); wait (1);
    };

    // ---------------------------------------------------------------- setup
    run ([this]
    {
        if (auto* s = daw.properties.getUserSettings()) juce::ignoreUnused (s);
        daw.dirty = false;
    });
    waitUntil ([this] { return window.getPeer() != nullptr && window.isShowing(); }, 120);
    wait (20);

    chapter ("JuceDAW", "A digital audio workstation built with the JUCE framework.\n"
                        "Let's produce a track from an empty project, live in the app.", 120);

    caption ("Ctrl+N  -  start from an empty project");
    moveTo ([this] { return juce::Point<float> ((float) width * 0.5f, (float) height * 0.3f); }, 20);
    key (K ('n', ctrl, 0), "Ctrl + N");
    wait (30);

    // ---------------------------------------------------------------- tempo
    caption ("Set the tempo: 124 BPM");
    {
        auto bpmBox = centreOf ([this]() -> juce::Component*
        {
            auto* s = find<juce::Slider> ([] (juce::Slider& sl) { return sl.getSliderStyle() == juce::Slider::IncDecButtons; });
            if (s == nullptr) return nullptr;
            for (auto* c : s->getChildren()) if (dynamic_cast<juce::Label*> (c) != nullptr) return c;
            return s;
        });
        doubleClick (bpmBox);
        key (K ('a', ctrl, 0));
        typeText ("124", 1);
        wait (6);
        key (K (K::returnKey));
        wait (25);
    }

    // ---------------------------------------------------------------- drums
    caption ("Drums: rename the track and load the built-in drum machine");
    doubleClick (headerName ([this] { return daw.project->tracks.empty() ? juce::String() : daw.project->tracks.front()->name; }));
    key (K ('a', ctrl, 0));
    typeText ("Drums", 1);
    key (K (K::returnKey));
    wait (10);
    click (tab ("Devices"));
    click (combo ("Drum Machine"));
    pickFromMenu ("Drum Machine");
    wait (15);

    caption ("Double-click the lane at bar 5 to create a clip, then open it");
    doubleClick (lanePoint ("Drums", 16.6));
    wait (10);
    doubleClick (lanePoint ("Drums", 17.5));
    wait (10);
    caption ("Grid 1/16, then draw a beat: kick, clap, hats, shaker", true);
    click (combo ("1/16"));
    pickFromMenu ("1/16");
    scrollPianoTo (50);
    wait (10);
    for (int b = 0; b < 4; ++b) drawNote (b, 36, b == 0 ? 14 : 6);            // four-on-the-floor kick
    for (int b : { 1, 3 }) drawNote (b, 40);                                  // clap on 2 and 4
    for (int b = 0; b < 4; ++b) drawNote (b + 0.5, 39);                       // open hat off-beats
    for (int b = 0; b < 4; ++b) { drawNote (b + 0.25, 46); drawNote (b + 0.75, 46); }   // shaker 16ths
    wait (20);

    caption ("Ctrl+D duplicates the clip: fill bars 5 to 16");
    click (lanePoint ("Drums", 17.0, 0.35f));
    for (int i = 0; i < 11; ++i) { key (K ('d', ctrl, 0), "Ctrl + D"); wait (5); }
    wait (15);

    caption ("Space to listen");
    click (rulerPoint (16.0));
    key (K (K::spaceKey), "Space");
    wait (framesFor (8.0));
    key (K (K::spaceKey), "Space");
    wait (8);

    // ---------------------------------------------------------------- bass
    caption ("Ctrl+T adds a track: the bass");
    key (K ('t', ctrl, 0), "Ctrl + T");
    wait (15);
    doubleClick (headerName ([this] { return daw.project->tracks.size() > 1 ? daw.project->tracks[1]->name : juce::String(); }));
    key (K ('a', ctrl, 0));
    typeText ("Bass", 1);
    key (K (K::returnKey));
    wait (8);
    caption ("Pick a factory preset: Sub Bass");
    click (tab ("Devices"));
    preset ("Sub Bass");
    wait (10);

    caption ("Draw an off-beat bassline: F - Db - Ab - Eb");
    doubleClick (lanePoint ("Bass", 16.6));
    wait (8);
    doubleClick (lanePoint ("Bass", 17.5));
    wait (8);
    click (combo ("1/16T"));
    pickFromMenu ("1/8");
    scrollPianoTo (58);
    {
        const int roots[] = { 41, 37, 44, 39 };
        for (int bar = 0; bar < 4; ++bar)
        {
            scrollPianoTo (roots[bar] + 14);   // the root and its octave both in view
            for (int k = 0; k < 4; ++k)
                drawNote (bar * 4 + k + 0.5, roots[bar] + (k == 3 ? 12 : 0), (bar == 0 && k == 0) ? 14 : 5);
        }
    }
    wait (15);
    caption ("Duplicate it twice to reach bar 16");
    click (lanePoint ("Bass", 18.0, 0.35f));
    for (int i = 0; i < 2; ++i) { key (K ('d', ctrl, 0), "Ctrl + D"); wait (8); }
    click (rulerPoint (16.0));
    key (K (K::spaceKey), "Space");
    caption ("Drums + bass");
    wait (framesFor (16.0));
    key (K (K::spaceKey), "Space");
    wait (8);

    // ---------------------------------------------------------------- scripted harmony
    caption ("Script console: generate chords, arp and a lead melody with JavaScript");
    click (tab ("Script"));
    click (centreOf ([this]() -> juce::Component*
    {
        return find<juce::TextEditor> ([] (juce::TextEditor& e) { return ! e.isReadOnly() && e.isMultiLine(); });
    }, { 0.5f, 0.3f }));
    key (K ('a', ctrl, 0), "Ctrl + A");
    typeText ("// Fm - Db - Ab - Eb, one chord per bar\n"
              "var chords = [[53,56,60], [53,56,61], [51,56,60], [51,55,58]];\n"
              "var pad = daw.addClip(daw.addTrack(\"midi\", \"Pad\"), 0, 80);\n"
              "var arp = daw.addClip(daw.addTrack(\"midi\", \"Arp\"), 0, 80);\n"
              "for (var bar = 0; bar < 20; ++bar)\n"
              "  for (var k = 0; k < 3; ++k) {\n"
              "    var note = chords[bar % 4][k];\n"
              "    daw.addNote(pad, note, bar * 4, 4, 0.7);\n"
              "    daw.addNote(arp, note + 12, bar * 4, 4, 0.8);\n"
              "  }\n"
              "// lead melody from bar 9: [pitch, beat, length]\n"
              "var melody = [[72,0,1.5],[68,1.5,0.5],[65,2,1],[67,3,1], [68,4,1.5],[65,5.5,0.5],[61,6,1],[63,7,1],\n"
              "              [63,8,1.5],[60,9.5,0.5],[68,10,1],[72,11,1], [70,12,3],[67,15,1]];\n"
              "var lead = daw.addClip(daw.addTrack(\"midi\", \"Lead\"), 32, 48);\n"
              "for (var rep = 0; rep < 3; ++rep)\n"
              "  for (var i = 0; i < melody.length; ++i)\n"
              "    daw.addNote(lead, melody[i][0], rep * 16 + melody[i][1], melody[i][2], 0.85);\n"
              "daw.print(\"Pad, Arp and Lead ready - \" + daw.trackCount() + \" tracks\");\n", 7);
    wait (15);
    click (button ("Run Script"));
    wait (40);

    // ---------------------------------------------------------------- sound design
    caption ("Pad: Warm Pad preset");
    click (headerName ([] { return juce::String ("Pad"); }));
    click (tab ("Devices"));
    preset ("Warm Pad");
    wait (10);

    caption ("Arp: Pluck preset + the arpeggiator MIDI effect");
    click (headerName ([] { return juce::String ("Arp"); }));
    preset ("Pluck");
    click (toggle ("Arpeggiator"));
    click (combo ("1/16T"));
    pickFromMenu ("1/16");
    click (combo ("3 oct"));
    pickFromMenu ("2 oct");
    wait (10);
    caption ("Lead: Supersaw Lead preset");
    click (headerName ([] { return juce::String ("Lead"); }));
    preset ("Supersaw Lead");
    wait (8);
    caption ("Effect rack: delay and reverb on the Arp and Lead, reverb on the Pad");
    click (headerName ([] { return juce::String ("Arp"); }));
    smoothScroll (devicesViewport, { 900, 0 }, 30);
    run ([this, devicesViewport]
    {
        // make sure Delay and Reverb are in view, whatever the panel width
        if (auto* vp = devicesViewport())
            if (auto* r = find<juce::ToggleButton> ([] (juce::ToggleButton& b) { return b.getButtonText() == "Reverb"; }))
            {
                const auto rel = vp->getViewedComponent()->getLocalPoint (r, juce::Point<int>());
                vp->setViewPosition (juce::jmax (0, rel.x - vp->getViewWidth() + 360), 0);
            }
    });
    wait (8);
    click (toggle ("Delay"));
    click (toggle ("Reverb"));
    click (headerName ([] { return juce::String ("Lead"); }));
    click (toggle ("Delay"));
    click (toggle ("Reverb"));
    click (headerName ([] { return juce::String ("Pad"); }));
    click (toggle ("Reverb"));
    wait (10);
    smoothScroll (devicesViewport, { 0, 0 }, 25);

    // ---------------------------------------------------------------- automation
    caption ("Automation: show the Arp's lane and pick Synth Cutoff");
    click (headerButton ("Arp", "A"));
    wait (10);
    click (centreOf ([this]() -> juce::Component*
    {
        if (auto* h = findTrackHeader ("Arp"))
            for (auto* c : h->getChildren())
                if (auto* cb = dynamic_cast<juce::ComboBox*> (c); cb != nullptr && cb->isVisible())
                    for (int i = 0; i < cb->getNumItems(); ++i)
                        if (cb->getItemText (i).contains ("Cutoff")) return cb;
        return nullptr;
    }));
    pickFromMenu ("Synth Cutoff");
    wait (10);
    caption ("Ctrl + drag draws a filter sweep that opens over 8 bars");
    moveTo (lanePoint ("Arp", 0.3, 1.72f), 16);
    run ([this] { heldMods = juce::ModifierKeys (juce::ModifierKeys::commandModifier); overlay.badge = "Ctrl + drag"; overlay.badgeAge = 0; });
    press();
    dragTo (lanePoint ("Arp", 31.5, 1.12f), 60, [] (float t) { return t * t; });
    release();
    run ([this] { heldMods = {}; juce::ModifierKeys::currentModifiers = {}; });
    wait (20);

    // ---------------------------------------------------------------- mix
    caption ("Mixer: balance the levels while it plays");
    click (tab ("Mixer"));
    key (K (K::homeKey), "Home");
    key (K (K::spaceKey), "Space");
    wait (40);
    {
        auto fader = [this] (const juce::String& track, float frac)
        {
            return [this, track, frac]
            {
                auto* t = trackNamed (track);
                if (t == nullptr) return cursor;
                const auto id = t->id;
                auto* strip = find<ChannelStrip> ([id] (ChannelStrip& s) { return s.trackId == id; });
                if (strip == nullptr) return cursor;
                for (auto* c : strip->getChildren())
                    if (auto* s = dynamic_cast<juce::Slider*> (c); s != nullptr && s->getSliderStyle() == juce::Slider::LinearVertical)
                    {
                        const auto pos = (float) s->getPositionOfValue (s->getValue());
                        return toWindow (*s, { (float) s->getWidth() * 0.5f, frac < 0 ? pos : pos + frac });
                    }
                return cursor;
            };
        };
        moveTo (fader ("Drums", -1), 16);
        press();
        dragTo ([this] { return cursor + juce::Point<float> (0, 45); }, 18);
        release();
        wait (10);
        moveTo (fader ("Arp", -1), 14);
        press();
        dragTo ([this] { return cursor + juce::Point<float> (0, -16); }, 16);
        release();
    }
    wait (framesFor (16.0));
    key (K (K::spaceKey), "Space");
    wait (10);

    // ---------------------------------------------------------------- notation
    caption ("Score view: the lead melody as notation, with MusicXML export");
    click (lanePoint ("Lead", 34.0, 0.35f));
    click (tab ("Score"));
    wait (75);

    // ---------------------------------------------------------------- final playback
    caption ({});
    key (K ('-', ctrl, 0), "Ctrl + -");
    wait (10);
    chapter ("The track", "20 bars  -  124 BPM  -  F minor\nbuilt in a few minutes, entirely inside JuceDAW", 90);
    click (tab ("Mixer"), 10);
    key (K ('f', {}, 'f'));   // follow off: the whole song fits on screen
    key (K (K::homeKey));
    key (K (K::spaceKey), "Space");
    caption ("Real-time engine: lock-free snapshots, tracks rendered on several cores");
    wait (framesFor (24.0));
    caption ("Built-in synth, drum machine, arpeggiator, effects and automation", true);
    click (lanePoint ("Lead", 34.0, 0.35f), 16);
    click (tab ("Piano Roll"));
    wait (framesFor (20.0) - 32);
    caption ("Every action in this video was performed by an automated UI script", true);
    click (tab ("Devices"));
    wait (framesFor (16.0) - 21);
    caption ({});
    click (tab ("Mixer"));
    wait (framesFor (21.5) - 21);   // through bar 20 plus a short reverb tail
    key (K (K::spaceKey));
    wait (20);

    chapter ("JuceDAW", "Arrangement  -  Piano roll  -  Mixer  -  Session clips  -  Score + MusicXML\n"
                        "Synth  -  Drum machine  -  MIDI effects  -  Effect rack  -  Automation\n"
                        "VST3 / LV2 hosting  -  Scripting  -  MPE  -  Undo history  -  Offline export", 150);
}

//==============================================================================
// the tutorial: the same track, slowly, with narration and subtitles
//==============================================================================
void DemoDriver::buildTutorialScript()
{
    using K = juce::KeyPress;
    const auto ctrl = juce::ModifierKeys::commandModifier;
    const double beatSeconds = 60.0 / 124.0;
    auto framesFor = [beatSeconds] (double beats) { return (int) std::lround (beats * beatSeconds * fps); };

    // ---- helpers (same targets as the demo) ----
    auto tabComp = [this] (const juce::String& name) { return [this, name] { return (juce::Component*) findTab (name); }; };
    auto tab = [this, tabComp] (const juce::String& name) { return centreOf (tabComp (name)); };
    auto buttonComp = [this] (const juce::String& text) { return [this, text] { return (juce::Component*) findButton (text); }; };
    auto button = [this, buttonComp] (const juce::String& text) { return centreOf (buttonComp (text)); };
    auto comboComp = [this] (const juce::String& item) { return [this, item] { return (juce::Component*) findComboWithItem (item); }; };
    auto combo = [this, comboComp] (const juce::String& item) { return centreOf (comboComp (item)); };
    auto headerName = [this] (std::function<juce::String()> name)
    {
        return centreOf ([this, name] { return findTrackHeader (name()); }, { 0.2f, 0.12f });
    };
    auto named = [] (const char* n) { return [n] { return juce::String (n); }; };
    auto headerButtonComp = [this] (const juce::String& track, const juce::String& text)
    {
        return [this, track, text]() -> juce::Component*
        {
            if (auto* h = findTrackHeader (track))
                for (auto* c : h->getChildren())
                    if (auto* b = dynamic_cast<juce::Button*> (c); b != nullptr && b->getButtonText() == text) return b;
            return nullptr;
        };
    };
    auto pianoViewport = [this]() -> juce::Viewport*
    {
        auto* pr = find<PianoRoll> ([] (PianoRoll&) { return true; });
        return pr != nullptr ? pr->grid.findParentComponentOfClass<juce::Viewport>() : nullptr;
    };
    auto scrollPianoTo = [this, pianoViewport] (int topPitch)
    {
        run ([this, pianoViewport, topPitch]
        {
            if (auto* pr = find<PianoRoll> ([] (PianoRoll&) { return true; }))
                if (auto* vp = pianoViewport())
                    vp->setViewPosition (0, pr->pitchToY (topPitch));
        });
        wait (6);
    };
    auto devicesViewport = [this]() -> juce::Viewport*
    {
        auto* t = find<juce::ToggleButton> ([] (juce::ToggleButton& b) { return b.getButtonText() == "Arpeggiator"; });
        return t != nullptr ? t->findParentComponentOfClass<juce::Viewport>() : nullptr;
    };
    auto toggleComp = [this] (const juce::String& text)
    {
        return [this, text] { return (juce::Component*) find<juce::ToggleButton> ([text] (juce::ToggleButton& b) { return b.getButtonText() == text; }); };
    };
    auto toggle = [this, toggleComp] (const juce::String& text) { return centreOf (toggleComp (text), { 0.12f, 0.5f }); };
    // a pulsing frame around a control, so the viewer knows where to look
    auto spot = [this] (std::function<juce::Component*()> getter, int frames = 75)
    {
        highlight ([this, getter]
        {
            if (auto* c = getter()) return window.getLocalArea (c, c->getLocalBounds()).toFloat();
            return juce::Rectangle<float>();
        }, frames);
    };
    auto preset = [this, button] (const juce::String& name)
    {
        click (button ("Presets..."));
        waitUntil ([this] { return findMenuItem ("Factory") != nullptr; }, 60);
        wait (10);
        moveTo ([this] { auto* c = findMenuItem ("Factory"); return c != nullptr ? toWindow (*c, c->getLocalBounds().toFloat().getCentre()) : cursor; }, 12);
        wait (10);
        pickFromMenu (name, 16);
    };
    auto drawNote = [this] (double beat, int pitch, int moveFrames = 7)
    {
        moveTo (notePoint (beat, pitch), moveFrames);
        wait (2);
        press(); wait (2); release(); wait (3);
    };
    auto step = [this] (const juce::String& label) { run ([this, label] { overlay.stepLabel = label; }); };
    auto bpmLabel = [this]() -> juce::Component*
    {
        auto* s = find<juce::Slider> ([] (juce::Slider& sl) { return sl.getSliderStyle() == juce::Slider::IncDecButtons; });
        if (s == nullptr) return nullptr;
        for (auto* c : s->getChildren()) if (dynamic_cast<juce::Label*> (c) != nullptr) return c;
        return s;
    };
    auto rename = [this] (std::function<juce::String()> current, const juce::String& newName, auto headerTarget)
    {
        doubleClick (headerTarget (current));
        wait (8);
        key (K ('a', juce::ModifierKeys::commandModifier, 0));
        typeText (newName, 1);
        wait (8);
        key (K (K::returnKey));
        wait (15);
    };

    // ================================================================ intro
    run ([this] { daw.dirty = false; });
    waitUntil ([this] { return window.getPeer() != nullptr && window.isShowing(); }, 120);
    wait (20);
    run ([this] { overlay.chapterTitle = "Make this track in JuceDAW"; overlay.chapterSub = "A step-by-step lesson\n\nDrums  -  Bass  -  Chords  -  Arpeggio  -  Lead melody\n124 BPM  -  F minor  -  20 bars";
                  overlay.chapterFrames = 1000000; overlay.chapterAge = 0; });
    narrate ("Welcome! In this lesson, we'll rebuild the track from the JuceDAW demo video, one step at a time.");
    narrate ("It has five parts: drums, a bass line, chords, an arpeggio, and a lead melody. It's in F minor, at 124 beats per minute.");
    narrate ("Follow along at your own pace. Pause the video whenever you need to.");
    run ([this] { overlay.chapterFrames = overlay.chapterAge + 12; });
    wait (14);

    // ================================================================ 1. new project + tempo
    chapter ("Step 1", "A new project at 124 BPM", 75);
    step ("1  New project");
    say ("First, start from an empty project. Press Control and N.");
    moveTo ([this] { return juce::Point<float> ((float) width * 0.5f, (float) height * 0.32f); }, 20);
    waitNarration (0);
    key (K ('n', ctrl, 0), "Ctrl + N");
    wait (30);
    narrate ("You get one empty MIDI track. That will become our drums.");

    say ("Next, the tempo. It's this number at the top, next to B P M.");
    spot (bpmLabel, 120);
    moveTo (centreOf (bpmLabel), 18);
    waitNarration (6);
    narrate ("Double-click it, type one hundred twenty-four, and press Enter.", 4);
    doubleClick (centreOf (bpmLabel));
    key (K ('a', ctrl, 0));
    typeText ("124", 1);
    wait (14);
    key (K (K::returnKey), "Enter");
    wait (25);
    narrate ("The tempo is now 124 beats per minute.", 20);

    // ================================================================ 2. drums
    chapter ("Step 2", "Drums: the built-in drum machine", 75);
    step ("2  Drums");
    say ("Let's give the track a name. Double-click its name on the left, and type Drums.");
    spot ([this] { return daw.project->tracks.empty() ? nullptr : findTrackHeader (daw.project->tracks.front()->name); }, 110);
    waitNarration (0);
    rename ([this] { return daw.project->tracks.empty() ? juce::String() : daw.project->tracks.front()->name; }, "Drums", headerName);

    say ("Now choose its sound. Open the Devices tab at the bottom of the window.");
    spot (tabComp ("Devices"), 90);
    waitNarration (0);
    click (tab ("Devices"));
    wait (15);
    say ("In the instrument menu, pick Drum Machine. It comes with a full drum kit.");
    spot (comboComp ("Drum Machine"), 100);
    waitNarration (0);
    click (combo ("Drum Machine"));
    pickFromMenu ("Drum Machine", 18);
    wait (20);

    say ("The drums start at bar five. Double-click the empty lane at bar five to create a clip.");
    moveTo (lanePoint ("Drums", 16.6), 24);
    waitNarration (0);
    doubleClick (lanePoint ("Drums", 16.6));
    wait (20);
    narrate ("A one-bar clip appears. Double-click the clip to open it in the piano roll.", 0);
    doubleClick (lanePoint ("Drums", 17.5));
    wait (20);

    say ("Set the grid to one sixteenth, so notes snap to sixteenth notes.");
    spot (comboComp ("1/16"), 100);
    waitNarration (0);
    click (combo ("1/16"));
    pickFromMenu ("1/16", 16);
    scrollPianoTo (50);
    say ("Because this is a drum track, the piano roll is in Drum Mode: each row is labelled with its drum sound.");
    spot (buttonComp ("Drum Mode"), 120);
    waitNarration (25);

    say ("Click to place a note. Put a kick drum on every beat: four kicks in the bar.");
    moveTo (notePoint (0, 36), 20);
    waitNarration (6);
    for (int b = 0; b < 4; ++b) { drawNote (b, 36, b == 0 ? 10 : 14); wait (6); }
    wait (20);
    say ("Add a clap on beats two and four.");
    waitNarration (0);
    for (int b : { 1, 3 }) { drawNote (b, 40, 16); wait (8); }
    wait (20);
    say ("Now an open hi-hat on every off-beat, halfway between the kicks.");
    waitNarration (0);
    for (int b = 0; b < 4; ++b) { drawNote (b + 0.5, 39, 14); wait (6); }
    wait (20);
    say ("Finally, the shaker. It plays on the second and fourth sixteenth of every beat. That's eight notes.");
    waitNarration (0);
    for (int b = 0; b < 4; ++b) { drawNote (b + 0.25, 46, 10); drawNote (b + 0.75, 46, 10); }
    wait (20);
    narrate ("That's the whole drum pattern. Kick, clap, open hat, and shaker.", 20);

    say ("Now we fill bars five to sixteen. Click the clip to select it, then press Control D to duplicate it.");
    waitNarration (0);
    click (lanePoint ("Drums", 17.0, 0.35f), 20);
    wait (10);
    for (int i = 0; i < 3; ++i) { key (K ('d', ctrl, 0), "Ctrl + D"); wait (24); }
    narrate ("Each copy lands right after the last one. Keep going until the drums reach bar sixteen. That's eleven copies in total.", 0);
    for (int i = 3; i < 11; ++i) { key (K ('d', ctrl, 0), "Ctrl + D"); wait (10); }
    wait (20);

    say ("Let's listen. Click bar five in the ruler, then press the space bar to play.");
    spot ([this] { return (juce::Component*) find<TimelineRuler> ([] (TimelineRuler&) { return true; }); }, 80);
    waitNarration (0);
    click (rulerPoint (16.0), 18);
    key (K (K::spaceKey), "Space");
    wait (framesFor (8.0));
    key (K (K::spaceKey), "Space");
    wait (15);
    narrate ("Press space again to stop.", 15);

    // ================================================================ 3. bass
    chapter ("Step 3", "Bass: an off-beat bass line", 75);
    step ("3  Bass");
    say ("Add a second track with Control T, and name it Bass.");
    waitNarration (0);
    key (K ('t', ctrl, 0), "Ctrl + T");
    wait (20);
    rename ([this] { return daw.project->tracks.size() > 1 ? daw.project->tracks[1]->name : juce::String(); }, "Bass", headerName);

    say ("This track uses the built-in synth. In Devices, open Presets, then Factory, and choose Sub Bass.");
    click (tab ("Devices"));
    spot (buttonComp ("Presets..."), 120);
    waitNarration (0);
    preset ("Sub Bass");
    wait (20);

    say ("Create a clip at bar five and open it, just like before.");
    waitNarration (0);
    doubleClick (lanePoint ("Bass", 16.6));
    wait (12);
    doubleClick (lanePoint ("Bass", 17.5));
    wait (15);
    say ("Set the grid to one eighth. This isn't a drum track, so the piano roll shows a normal keyboard.");
    click (combo ("1/16T"));
    pickFromMenu ("1/8", 16);
    scrollPianoTo (58);
    waitNarration (20);

    say ("The bass plays on the off-beats: four notes per bar, between the beats.");
    waitNarration (6);
    narrate ("It follows the chords: F in the first bar, then D flat, then A flat, then E flat. One root note per bar.");
    narrate ("The fourth note of each bar jumps up an octave. That gives the line a little bounce.");
    {
        const int roots[] = { 41, 37, 44, 39 };
        const char* lines[] = { "Bar one: F, F, F, and F an octave higher.", "Bar two: D flat.", "Bar three: A flat.", "Bar four: E flat." };
        for (int bar = 0; bar < 4; ++bar)
        {
            say (lines[bar]);
            scrollPianoTo (roots[bar] + 14);   // the root and its octave both in view
            wait (8);
            for (int k = 0; k < 4; ++k)
                drawNote (bar * 4 + k + 0.5, roots[bar] + (k == 3 ? 12 : 0), k == 0 ? 18 : 12);
            waitNarration (10);
        }
    }
    wait (15);
    say ("The clip grew to four bars. Select it and press Control D twice, so the bass also runs to bar sixteen.");
    waitNarration (0);
    click (lanePoint ("Bass", 18.0, 0.35f), 20);
    for (int i = 0; i < 2; ++i) { key (K ('d', ctrl, 0), "Ctrl + D"); wait (20); }
    say ("Play it with the drums.");
    click (rulerPoint (16.0), 16);
    key (K (K::spaceKey), "Space");
    wait (framesFor (16.0));
    key (K (K::spaceKey), "Space");
    wait (15);

    // ================================================================ 4. chords, arp and lead (script)
    chapter ("Step 4", "Chords, arpeggio and lead with a short script", 75);
    step ("4  Chords and melody");
    narrate ("The other three parts have a lot of notes. You could draw them by hand, but a short script in the Script tab is quicker.");
    narrate ("You can pause the video and copy the code. I'll explain each part as I type.");
    click (tab ("Script"));
    click (centreOf ([this]() -> juce::Component*
    {
        return find<juce::TextEditor> ([] (juce::TextEditor& e) { return ! e.isReadOnly() && e.isMultiLine(); });
    }, { 0.5f, 0.3f }));
    key (K ('a', ctrl, 0), "Ctrl + A");
    wait (10);

    say ("First, the four chords, one per bar: F minor, D flat, A flat, and E flat. Each chord is a list of three MIDI note numbers.");
    typeText ("// Fm - Db - Ab - Eb, one chord per bar\n"
              "var chords = [[53,56,60], [53,56,61], [51,56,60], [51,55,58]];\n", 2);
    waitNarration (10);
    say ("Next, two new tracks called Pad and Arp, each with a clip that covers all twenty bars.");
    typeText ("var pad = daw.addClip(daw.addTrack(\"midi\", \"Pad\"), 0, 80);\n"
              "var arp = daw.addClip(daw.addTrack(\"midi\", \"Arp\"), 0, 80);\n", 2);
    waitNarration (10);
    say ("This loop goes through the twenty bars. It adds each chord to the Pad, and the same notes an octave higher to the Arp.");
    typeText ("for (var bar = 0; bar < 20; ++bar)\n"
              "  for (var k = 0; k < 3; ++k) {\n"
              "    var note = chords[bar % 4][k];\n"
              "    daw.addNote(pad, note, bar * 4, 4, 0.7);\n"
              "    daw.addNote(arp, note + 12, bar * 4, 4, 0.8);\n"
              "  }\n", 2);
    waitNarration (10);
    say ("Now the lead melody. Each note has a pitch, a start beat, and a length. It's four bars long.");
    typeText ("// lead melody from bar 9: [pitch, beat, length]\n"
              "var melody = [[72,0,1.5],[68,1.5,0.5],[65,2,1],[67,3,1], [68,4,1.5],[65,5.5,0.5],[61,6,1],[63,7,1],\n"
              "              [63,8,1.5],[60,9.5,0.5],[68,10,1],[72,11,1], [70,12,3],[67,15,1]];\n", 2);
    waitNarration (10);
    say ("Last, a Lead track that starts at bar nine. The melody is added three times in a row.");
    typeText ("var lead = daw.addClip(daw.addTrack(\"midi\", \"Lead\"), 32, 48);\n"
              "for (var rep = 0; rep < 3; ++rep)\n"
              "  for (var i = 0; i < melody.length; ++i)\n"
              "    daw.addNote(lead, melody[i][0], rep * 16 + melody[i][1], melody[i][2], 0.85);\n"
              "daw.print(\"Pad, Arp and Lead ready - \" + daw.trackCount() + \" tracks\");\n", 2);
    waitNarration (10);
    say ("Click Run Script.");
    spot (buttonComp ("Run Script"), 80);
    waitNarration (0);
    click (button ("Run Script"));
    wait (30);
    narrate ("Three new tracks appear in the arrangement: Pad, Arp, and Lead. Right now they all use the default synth sound.", 20);

    // ================================================================ 5. sounds
    chapter ("Step 5", "Sounds: presets, arpeggiator and effects", 75);
    step ("5  Sounds");
    say ("Select the Pad track by clicking its name. In Devices, load the factory preset Warm Pad.");
    waitNarration (0);
    click (headerName (named ("Pad")), 20);
    click (tab ("Devices"));
    preset ("Warm Pad");
    wait (20);

    say ("Now select the Arp track, and load the preset called Pluck.");
    waitNarration (0);
    click (headerName (named ("Arp")), 20);
    preset ("Pluck");
    wait (15);
    say ("Turn on the Arpeggiator. It plays the held chord one note at a time.");
    spot (toggleComp ("Arpeggiator"), 90);
    waitNarration (0);
    click (toggle ("Arpeggiator"));
    wait (15);
    say ("Set its rate to one sixteenth, and its range to two octaves.");
    waitNarration (0);
    click (combo ("1/16T"));
    pickFromMenu ("1/16", 16);
    click (combo ("3 oct"));
    pickFromMenu ("2 oct", 16);
    wait (20);

    say ("Select the Lead track, and choose the preset Supersaw Lead.");
    waitNarration (0);
    click (headerName (named ("Lead")), 20);
    preset ("Supersaw Lead");
    wait (20);

    say ("Now some space. Scroll the effect rack to the right, to find Delay and Reverb.");
    click (headerName (named ("Arp")), 20);
    smoothScroll (devicesViewport, { 900, 0 }, 40);
    run ([this, devicesViewport]
    {
        if (auto* vp = devicesViewport())
            if (auto* r = find<juce::ToggleButton> ([] (juce::ToggleButton& b) { return b.getButtonText() == "Reverb"; }))
            {
                const auto rel = vp->getViewedComponent()->getLocalPoint (r, juce::Point<int>());
                vp->setViewPosition (juce::jmax (0, rel.x - vp->getViewWidth() + 360), 0);
            }
    });
    waitNarration (6);
    say ("The Arp is still selected. Switch on Delay, and Reverb.");
    waitNarration (0);
    click (toggle ("Delay"));
    wait (10);
    click (toggle ("Reverb"));
    wait (15);
    say ("Do the same for the Lead: Delay and Reverb.");
    waitNarration (0);
    click (headerName (named ("Lead")), 20);
    click (toggle ("Delay"));
    wait (10);
    click (toggle ("Reverb"));
    wait (15);
    say ("And give the Pad just Reverb.");
    waitNarration (0);
    click (headerName (named ("Pad")), 20);
    click (toggle ("Reverb"));
    wait (20);
    smoothScroll (devicesViewport, { 0, 0 }, 30);

    // ================================================================ 6. automation
    chapter ("Step 6", "Automation: a filter sweep on the arpeggio", 75);
    step ("6  Automation");
    narrate ("Let's make the arpeggio open up slowly over the first eight bars. We'll do it with automation on the filter cutoff.");
    say ("Click the A button on the Arp track to show its automation lane.");
    spot (headerButtonComp ("Arp", "A"), 90);
    waitNarration (0);
    click (centreOf (headerButtonComp ("Arp", "A")));
    wait (20);
    say ("In the lane menu, choose Synth Cutoff.");
    waitNarration (0);
    click (centreOf ([this]() -> juce::Component*
    {
        if (auto* h = findTrackHeader ("Arp"))
            for (auto* c : h->getChildren())
                if (auto* cb = dynamic_cast<juce::ComboBox*> (c); cb != nullptr && cb->isVisible())
                    for (int i = 0; i < cb->getNumItems(); ++i)
                        if (cb->getItemText (i).contains ("Cutoff")) return cb;
        return nullptr;
    }));
    pickFromMenu ("Synth Cutoff", 16);
    wait (20);
    say ("Hold Control, and drag across the lane to draw a curve. Start low at bar one, and rise to high at bar nine.");
    moveTo (lanePoint ("Arp", 0.3, 1.72f), 20);
    waitNarration (6);
    run ([this] { heldMods = juce::ModifierKeys (juce::ModifierKeys::commandModifier); overlay.badge = "Ctrl + drag"; overlay.badgeAge = 0; });
    press();
    dragTo (lanePoint ("Arp", 31.5, 1.12f), 110, [] (float t) { return t * t; });
    release();
    run ([this] { heldMods = {}; juce::ModifierKeys::currentModifiers = {}; });
    wait (20);
    narrate ("The filter is dark at the start, and opens up just as the drums come in.", 20);

    // ================================================================ 7. mix
    chapter ("Step 7", "Mix: balance the levels", 75);
    step ("7  Mix");
    say ("Open the Mixer tab. Press Home to go back to the start, then space to play.");
    waitNarration (0);
    click (tab ("Mixer"));
    key (K (K::homeKey), "Home");
    key (K (K::spaceKey), "Space");
    wait (40);
    {
        auto fader = [this] (const juce::String& track)
        {
            return [this, track]
            {
                auto* t = trackNamed (track);
                if (t == nullptr) return cursor;
                const auto id = t->id;
                auto* strip = find<ChannelStrip> ([id] (ChannelStrip& s) { return s.trackId == id; });
                if (strip == nullptr) return cursor;
                for (auto* c : strip->getChildren())
                    if (auto* s = dynamic_cast<juce::Slider*> (c); s != nullptr && s->getSliderStyle() == juce::Slider::LinearVertical)
                        return toWindow (*s, { (float) s->getWidth() * 0.5f, (float) s->getPositionOfValue (s->getValue()) });
                return cursor;
            };
        };
        say ("The drums are a little loud. Drag the Drums fader down a bit.");
        moveTo (fader ("Drums"), 18);
        waitNarration (0);
        press();
        dragTo ([this] { return cursor + juce::Point<float> (0, 45); }, 30);
        release();
        wait (15);
        say ("Then nudge the Arp fader up, so the arpeggio comes through.");
        moveTo (fader ("Arp"), 18);
        waitNarration (0);
        press();
        dragTo ([this] { return cursor + juce::Point<float> (0, -16); }, 24);
        release();
    }
    narrate ("Trust your ears here. There's no perfect setting.", 0);
    wait (framesFor (6.0));
    key (K (K::spaceKey), "Space");
    wait (15);

    // ================================================================ 8. listen
    chapter ("Step 8", "Listen to the finished track", 75);
    step ("8  Listen");
    key (K ('-', ctrl, 0), "Ctrl + -");
    wait (10);
    click (tab ("Mixer"), 10);
    key (K ('f', {}, 'f'));
    key (K (K::homeKey));
    say ("That's everything. Press Home, then space, and listen to the whole track.");
    waitNarration (0);
    key (K (K::spaceKey), "Space");
    wait (framesFor (8.0));
    say ("Bars one to four: just the pad and the arpeggio, with the filter slowly opening.");
    wait (framesFor (8.0));
    say ("Bar five: the drums and the bass come in.");
    wait (framesFor (16.0));
    say ("Bar nine: the lead melody starts.");
    wait (framesFor (28.0));
    say ("After bar sixteen the drums stop, and the chords and melody play out to the end.");
    wait (framesFor (21.5));
    key (K (K::spaceKey));
    wait (20);
    step ({});

    run ([this] { overlay.chapterTitle = "You made it!"; overlay.chapterSub = "1  Ctrl+N, tempo 124\n2  Drums: drum machine, four-on-the-floor, Ctrl+D\n"
                                                                            "3  Bass: Sub Bass, off-beat F - Db - Ab - Eb\n4  Script: Pad, Arp, Lead\n"
                                                                            "5  Presets, arpeggiator, delay + reverb\n6  Cutoff automation   7  Mix   -   Ctrl+S to save";
                  overlay.chapterFrames = 1000000; overlay.chapterAge = 0; });
    narrate ("Here's a recap of the steps. Press Control S to save your project.");
    narrate ("Now try changing the chords, the melody, or the sounds, and make the track your own. Thanks for watching!", 40);
    run ([this] { overlay.chapterFrames = overlay.chapterAge + 12; });
    wait (14);
}
