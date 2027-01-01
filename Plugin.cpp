#include <juce_audio_utils/juce_audio_utils.h>

// Records up to 60 seconds of audio, lets you mark regions, reverses them.
class Processor : public juce::AudioProcessor
{
public:
    Processor() : AudioProcessor (BusesProperties()
        .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
        .withOutput ("Output", juce::AudioChannelSet::stereo(), true)) {}

    juce::AudioBuffer<float> take;
    std::atomic<int> length { 0 };
    std::atomic<bool> recording { false };
    double rate = 44100.0;

    void prepareToPlay (double sampleRate, int) override
    {
        const int size = (int) (sampleRate * 60.0);
        if (take.getNumSamples() != size)
        {
            recording = false;
            length = 0;
            rate = sampleRate;
            take.setSize (2, size);
            take.clear();
        }
    }
    void releaseResources() override {}

    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        auto out = l.getMainOutputChannelSet();
        return out == l.getMainInputChannelSet()
            && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
    }

    // Audio passes through untouched; we just keep a copy while recording.
    void processBlock (juce::AudioBuffer<float>& audio, juce::MidiBuffer&) override
    {
        if (! recording) return;
        const int start = length;
        const int n = juce::jmin (audio.getNumSamples(), take.getNumSamples() - start);
        if (n <= 0 || audio.getNumChannels() == 0) { recording = false; return; }
        for (int ch = 0; ch < 2; ++ch)
            take.copyFrom (ch, start, audio, juce::jmin (ch, audio.getNumChannels() - 1), 0, n);
        length = start + n;
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                     { return true; }
    const juce::String getName() const override         { return "VocalFlip"; }
    bool acceptsMidi() const override                   { return false; }
    bool producesMidi() const override                  { return false; }
    double getTailLengthSeconds() const override        { return 0.0; }
    int getNumPrograms() override                       { return 1; }
    int getCurrentProgram() override                    { return 0; }
    void setCurrentProgram (int) override               {}
    const juce::String getProgramName (int) override    { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override     {}
    void setStateInformation (const void*, int) override       {}
};

class Editor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit Editor (Processor& pr) : AudioProcessorEditor (pr), p (pr)
    {
        for (auto* b : { &record, &clear, &drag })
            addAndMakeVisible (b);

        record.onClick = [this]
        {
            if (p.recording) { p.recording = false; return; }
            regions.clear();
            p.length = 0;
            p.recording = true;
        };
        clear.onClick = [this] { regions.clear(); repaint(); };
        drag.addMouseListener (this, false);

        setSize (760, 320);
        startTimerHz (20);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff15151c));
        const auto area = wave();
        g.setColour (juce::Colour (0xff22222e));
        g.fillRect (area);

        const int len = p.length;
        if (len == 0)
        {
            g.setColour (juce::Colours::grey);
            g.drawText ("Press Record, then play your vocal", area, juce::Justification::centred);
            return;
        }

        g.setColour (juce::Colour (0x66ff5ca8));
        for (auto r : regions)
            g.fillRect ((float) (area.getX() + r.getStart() * area.getWidth() / len), (float) area.getY(),
                        r.getLength() * area.getWidth() / (float) len, (float) area.getHeight());

        g.setColour (juce::Colour (0xff7fe3d4));
        for (int x = 0; x < area.getWidth(); ++x)
        {
            const int a = (int) ((juce::int64) x * len / area.getWidth());
            const int b = (int) ((juce::int64) (x + 1) * len / area.getWidth());
            const float peak = p.take.getMagnitude (0, a, juce::jmax (1, b - a));
            const float h = juce::jmin (1.0f, peak) * area.getHeight() * 0.5f;
            g.drawVerticalLine (area.getX() + x, area.getCentreY() - h, area.getCentreY() + h + 1.0f);
        }
    }

    void resized() override
    {
        auto row = getLocalBounds().reduced (10).removeFromBottom (36);
        record.setBounds (row.removeFromLeft (140));
        row.removeFromLeft (10);
        clear.setBounds (row.removeFromLeft (140));
        drag.setBounds (row.removeFromRight (200));
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dragged = false;
        selecting = e.eventComponent == this && wave().contains (e.getPosition())
                    && ! p.recording && p.length > 0;
        if (selecting)
        {
            anchor = sampleAt (e.x);
            regions.add ({ anchor, anchor });
        }
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (e.eventComponent == &drag)
        {
            if (! dragged && e.getDistanceFromDragStart() > 5) { dragged = true; exportAndDrag(); }
        }
        else if (selecting && ! regions.isEmpty())
        {
            const int s = sampleAt (e.x);
            regions.set (regions.size() - 1, { juce::jmin (anchor, s), juce::jmax (anchor, s) });
            repaint();
        }
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (selecting && ! regions.isEmpty() && regions.getLast().isEmpty())
            regions.removeLast();
        selecting = false;
        repaint();
    }

private:
    juce::Rectangle<int> wave() const { return getLocalBounds().reduced (10).withTrimmedBottom (46); }

    int sampleAt (int x) const
    {
        const auto area = wave();
        const int pos = juce::jlimit (0, area.getWidth(), x - area.getX());
        return (int) ((juce::int64) pos * p.length / area.getWidth());
    }

    void exportAndDrag()
    {
        const int len = p.length;
        if (len == 0 || p.recording) return;

        juce::AudioBuffer<float> out (2, len);
        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom (ch, 0, p.take, ch, 0, len);

        for (auto r : regions)
        {
            out.reverse (r.getStart(), r.getLength());
            const int fade = juce::jmin (r.getLength() / 2, (int) (p.rate * 0.005));
            out.applyGainRamp (r.getStart(), fade, 0.0f, 1.0f);   // stops clicks
            out.applyGainRamp (r.getEnd() - fade, fade, 1.0f, 0.0f);
        }

        auto folder = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                          .getChildFile ("VocalFlip");
        folder.createDirectory();
        auto file = folder.getNonexistentChildFile ("flip", ".wav");

        auto stream = file.createOutputStream();
        if (stream == nullptr) return;
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer (
            wav.createWriterFor (stream.get(), p.rate, 2, 24, {}, 0));
        if (writer == nullptr) return;
        stream.release();   // the writer owns it now
        writer->writeFromAudioSampleBuffer (out, 0, len);
        writer.reset();     // finish the file before dragging it

        juce::DragAndDropContainer::performExternalDragDropOfFiles ({ file.getFullPathName() }, false, this);
    }

    void timerCallback() override
    {
        record.setButtonText (p.recording ? "Stop" : "Record");
        if (p.recording) repaint();
    }

    Processor& p;
    juce::TextButton record { "Record" }, clear { "Clear marks" }, drag { "Drag me into FL" };
    juce::Array<juce::Range<int>> regions;
    int anchor = 0;
    bool selecting = false, dragged = false;
};

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor(); }
