#include "VideoView.h"
#include "Dialogs.h"

namespace
{
    /** Runs `job` on a background thread, then `done` on the message thread (if the view still exists). */
    struct Job final : public juce::Thread
    {
        Job (std::function<void()> j) : juce::Thread ("Video job"), job (std::move (j)) {}
        void run() override { job(); }
        std::function<void()> job;
    };
}

VideoView::VideoView (Daw& d) : daw (d)
{
    setTitle ("Video");
    for (auto* b : { &loadButton, &removeButton, &audioButton, &exportButton })
    {
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (b);
    }
    loadButton.onClick = [this] { chooseVideo(); };
    removeButton.onClick = [this] { removeVideo(); };
    audioButton.onClick = [this] { importAudio(); };
    audioButton.setTooltip ("Put the video's sound on a new audio track, lined up with the picture");
    exportButton.onClick = [this] { exportVideo(); };
    exportButton.setTooltip ("Render the song and write a copy of the video with the mix as its sound");

    offsetLabel.setColour (juce::Label::textColourId, Theme::textDim);
    addAndMakeVisible (offsetLabel);
    offsetValue.setEditable (true);
    offsetValue.setColour (juce::Label::backgroundColourId, Theme::panelLight);
    offsetValue.setTooltip ("Where the video starts on the timeline, in seconds (negative = the song starts inside the video)");
    offsetValue.onTextChange = [this]
    {
        daw.snapshot ("Video Offset");
        daw.project->videoOffset = offsetValue.getText().getDoubleValue();
        daw.project->changed();
    };
    addAndMakeVisible (offsetValue);
    status.setColour (juce::Label::textColourId, Theme::textDim);
    addAndMakeVisible (status);

    decoder.onNewFrame = [safe = juce::WeakReference<VideoView> (this)]
    {
        juce::MessageManager::callAsync ([safe] { if (safe != nullptr) safe->repaint (safe->pictureBounds()); });
    };

    daw.project->addChangeListener (this);
    syncToProject();
    startTimerHz (30);
}

VideoView::~VideoView()
{
    daw.project->removeChangeListener (this);
    if (worker != nullptr) worker->stopThread (-1);
    thumbPool.removeAllJobs (true, 30000);
    decoder.close();
}

void VideoView::changeListenerCallback (juce::ChangeBroadcaster*) { syncToProject(); }

void VideoView::syncToProject()
{
    auto& p = *daw.project;
    if (! offsetValue.isBeingEdited())
        offsetValue.setText (juce::String (p.videoOffset, 2), juce::dontSendNotification);

    if (p.videoFile == loadedFile) return;
    loadedFile = p.videoFile;
    thumbs.clear();
    decoder.close();
    if (loadedFile == juce::File())
    {
        status.setText (Video::toolsAvailable() ? "No video. Load one to score to picture." : "Video needs ffmpeg and ffprobe on the PATH.",
                        juce::dontSendNotification);
    }
    else
    {
        juce::String error;
        if (! decoder.open (loadedFile, 960, error))
            status.setText (error, juce::dontSendNotification);
        else
        {
            const auto& i = decoder.getInfo();
            status.setText (loadedFile.getFileName() + "  -  " + juce::String (i.width) + "x" + juce::String (i.height) + ", "
                              + juce::String (i.fps, 2) + " fps, " + juce::String (i.duration, 1) + " s" + (i.hasAudio ? ", with sound" : ""),
                            juce::dontSendNotification);
            // thumbnails in the background
            auto info = i;
            auto file = loadedFile;
            thumbPool.addJob ([file, info, safe = juce::WeakReference<VideoView> (this)]
            {
                auto images = Video::thumbnails (file, info, 24, 64);
                juce::MessageManager::callAsync ([safe, images, file]
                {
                    if (safe != nullptr && safe->loadedFile == file) { safe->thumbs = images; safe->repaint(); }
                });
            });
        }
    }
    const bool has = decoder.isOpen();
    removeButton.setEnabled (has);
    audioButton.setEnabled (has && decoder.getInfo().hasAudio);
    exportButton.setEnabled (has);
    repaint();
}

double VideoView::videoTimeAt (double beat) const
{
    return daw.project->beatToSeconds (beat) - daw.project->videoOffset;
}

void VideoView::timerCallback()
{
    if (! decoder.isOpen() || ! isShowing()) return;
    decoder.requestTime (videoTimeAt (daw.engine->getPosition()));
    repaint (stripBounds());
    if (worker != nullptr && ! worker->isThreadRunning()) { worker.reset(); busy.clear(); repaint(); }
}

juce::Rectangle<int> VideoView::stripBounds() const
{
    return getLocalBounds().removeFromBottom (80).reduced (8, 6);
}

juce::Rectangle<int> VideoView::pictureBounds() const
{
    auto r = getLocalBounds();
    r.removeFromTop (36);
    r.removeFromBottom (80);
    return r.reduced (8);
}

void VideoView::resized()
{
    auto bar = getLocalBounds().removeFromTop (36).reduced (6, 5);
    loadButton.setBounds (bar.removeFromLeft (110));
    bar.removeFromLeft (4);
    removeButton.setBounds (bar.removeFromLeft (70));
    bar.removeFromLeft (12);
    offsetLabel.setBounds (bar.removeFromLeft (90));
    offsetValue.setBounds (bar.removeFromLeft (64));
    bar.removeFromLeft (12);
    audioButton.setBounds (bar.removeFromLeft (140));
    bar.removeFromLeft (4);
    exportButton.setBounds (bar.removeFromLeft (170));
    bar.removeFromLeft (12);
    status.setBounds (bar);
}

void VideoView::paint (juce::Graphics& g)
{
    g.fillAll (Theme::background);
    g.setColour (Theme::panel);
    g.fillRect (getLocalBounds().removeFromTop (36));

    auto pic = pictureBounds();
    g.setColour (juce::Colours::black);
    g.fillRect (pic);
    double t = 0;
    auto img = decoder.getFrame (&t);
    const double want = videoTimeAt (daw.engine->getPosition());
    if (img.isValid() && want >= -1.0e-3 && want <= decoder.getInfo().duration + 0.1)
    {
        g.drawImageWithin (img, pic.getX(), pic.getY(), pic.getWidth(), pic.getHeight(), juce::RectanglePlacement::centred);
        g.setColour (juce::Colours::white.withAlpha (0.8f));
        g.setFont (juce::FontOptions (13.0f));
        const int frameNo = (int) std::floor (t * decoder.getInfo().fps + 1.0e-6);
        const int secs = (int) t;
        g.drawText (juce::String::formatted ("%02d:%02d:%02d:%02d  frame %d", secs / 3600, (secs / 60) % 60, secs % 60, (int) ((t - secs) * decoder.getInfo().fps), frameNo),
                    pic.reduced (8).removeFromBottom (18), juce::Justification::bottomRight);
    }
    else
    {
        g.setColour (Theme::textDim);
        g.setFont (juce::FontOptions (15.0f));
        g.drawText (decoder.isOpen() ? (want < 0 ? "Video starts at " + juce::String (daw.project->videoOffset, 2) + " s" : "End of video")
                                     : status.getText(),
                    pic, juce::Justification::centred);
    }

    // thumbnail strip
    auto strip = stripBounds();
    g.setColour (Theme::panelLight);
    g.fillRect (strip);
    if (! thumbs.empty())
    {
        const float w = (float) strip.getWidth() / (float) thumbs.size();
        for (size_t i = 0; i < thumbs.size(); ++i)
        {
            const juce::Rectangle<float> cell ((float) strip.getX() + w * (float) i, (float) strip.getY(), w, (float) strip.getHeight());
            juce::Graphics::ScopedSaveState ss (g);
            g.reduceClipRegion (cell.toNearestInt());
            g.drawImage (thumbs[i], cell, juce::RectanglePlacement::centred | juce::RectanglePlacement::fillDestination);
            g.setColour (juce::Colours::black.withAlpha (0.5f));
            g.drawVerticalLine ((int) cell.getX(), cell.getY(), cell.getBottom());
        }
    }
    if (decoder.isOpen() && decoder.getInfo().duration > 0)
    {
        const float x = (float) strip.getX() + (float) (juce::jlimit (0.0, 1.0, want / decoder.getInfo().duration) * strip.getWidth());
        g.setColour (Theme::playhead);
        g.fillRect (x - 1.0f, (float) strip.getY() - 3.0f, 2.0f, (float) strip.getHeight() + 6.0f);
    }

    if (busy.isNotEmpty())
    {
        g.setColour (juce::Colours::black.withAlpha (0.6f));
        g.fillRect (pic);
        g.setColour (juce::Colours::white);
        g.setFont (juce::FontOptions (16.0f));
        g.drawText (busy, pic, juce::Justification::centred);
    }
}

void VideoView::seekFromStrip (int x)
{
    if (! decoder.isOpen()) return;
    auto strip = stripBounds();
    const double secs = juce::jlimit (0.0, 1.0, (double) (x - strip.getX()) / strip.getWidth()) * decoder.getInfo().duration;
    daw.engine->setPosition (juce::jmax (0.0, daw.project->secondsToBeat (secs + daw.project->videoOffset)));
    repaint();
}

void VideoView::mouseDown (const juce::MouseEvent& e) { if (stripBounds().expanded (0, 4).contains (e.getPosition())) seekFromStrip (e.x); }
void VideoView::mouseDrag (const juce::MouseEvent& e) { if (stripBounds().expanded (0, 40).contains (e.getPosition())) seekFromStrip (e.x); }

bool VideoView::loadVideo (const juce::File& f, juce::String& error)
{
    Video::Info info;
    if (! Video::probe (f, info, error)) return false;
    daw.snapshot ("Load Video");
    daw.project->videoFile = f;
    daw.project->changed();
    return true;
}

void VideoView::chooseVideo()
{
    chooser = std::make_unique<juce::FileChooser> ("Load Video", juce::File::getSpecialLocation (juce::File::userMoviesDirectory),
                                                   "*.mp4;*.mov;*.mkv;*.webm;*.avi;*.m4v");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
    {
        juce::String error;
        if (fc.getResult() != juce::File() && ! loadVideo (fc.getResult(), error))
            Dialogs::warn ("Load Video", error);
    });
}

void VideoView::removeVideo()
{
    daw.snapshot ("Remove Video");
    daw.project->videoFile = juce::File();
    daw.project->changed();
}

void VideoView::setBusy (const juce::String& message)
{
    busy = message;
    repaint();
}

void VideoView::importAudio()
{
    if (worker != nullptr || ! decoder.isOpen()) return;
    const auto video = loadedFile;
    auto folder = daw.project->file != juce::File() ? daw.project->file.getParentDirectory() : video.getParentDirectory();
    if (! folder.hasWriteAccess()) folder = juce::File::getSpecialLocation (juce::File::tempDirectory);
    const auto wav = folder.getNonexistentChildFile (video.getFileNameWithoutExtension() + " (audio)", ".wav");
    setBusy ("Extracting audio...");
    worker = std::make_unique<Job> ([video, wav, safe = juce::WeakReference<VideoView> (this)]
    {
        juce::String error;
        const bool ok = Video::extractAudio (video, wav, error);
        juce::MessageManager::callAsync ([safe, ok, error, wav]
        {
            if (safe == nullptr) return;
            auto& d = safe->daw;
            if (! ok) { Dialogs::warn ("Import Video Audio", error); return; }
            d.snapshot ("Import Video Audio");
            auto& p = *d.project;
            auto* t = p.addTrack (Track::Type::Audio, "Video Audio");
            const double offset = p.videoOffset;
            juce::String err;
            if (auto* c = p.addAudioClip (*t, wav, p.secondsToBeat (juce::jmax (0.0, offset)), &err))
            {
                if (offset < 0)
                {
                    // the song starts inside the video: skip the part before beat 0
                    const juce::ScopedLock sl (p.lock);
                    c->sourceOffset = -offset;
                    c->length = juce::jmax (0.25, c->length - p.secondsToBeat (-offset));
                }
                c->name = "Video Audio";
                p.changed();
                d.selectTrack (t->id);
            }
            else Dialogs::warn ("Import Video Audio", err);
        });
    });
    worker->startThread();
}

void VideoView::exportVideo()
{
    if (worker != nullptr || ! decoder.isOpen()) return;
    chooser = std::make_unique<juce::FileChooser> ("Export Video with Mix",
        loadedFile.getSiblingFile (loadedFile.getFileNameWithoutExtension() + " (mix).mp4"), "*.mp4");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting, [this] (const juce::FileChooser& fc)
    {
        auto out = fc.getResult();
        if (out == juce::File()) return;
        out = out.withFileExtension (".mp4");
        const auto video = loadedFile;
        const double offset = daw.project->videoOffset;
        daw.engine->stop();
        AudioEngine::ExportOptions o;
        o.file = juce::File::createTempFile (".wav");
        o.sampleRate = 48000.0;
        o.endBeat = juce::jmax (daw.project->getEndBeat(), daw.project->secondsToBeat (offset + decoder.getInfo().duration));
        o.tailSeconds = 0.5;
        setBusy ("Rendering the mix...");
        worker = std::make_unique<Job> ([this, o, video, offset, out, safe = juce::WeakReference<VideoView> (this)]
        {
            juce::String error;
            bool ok = daw.engine->exportAudio (o, [] (double) { return true; }, error);
            if (ok)
            {
                juce::MessageManager::callAsync ([safe] { if (safe != nullptr) safe->setBusy ("Writing the video..."); });
                ok = Video::muxWithAudio (video, o.file, offset, out, error);
            }
            o.file.deleteFile();
            juce::MessageManager::callAsync ([ok, error, out]
            {
                if (ok) Dialogs::info ("Export Video", "Wrote " + out.getFullPathName());
                else    Dialogs::warn ("Export Video", error);
            });
        });
        worker->startThread();
    });
}
