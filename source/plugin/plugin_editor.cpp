/*
  ==============================================================================

    3DQ editor: shows the native sphere and keeps its bands in sync with the
    processor's band parameters.

    Band sync:
      - The sphere reports every edit through onBandsEdited; a band's id is its
        parameter slot (0..maxBands-1).
      - When the host changes band parameters (automation, preset load, undo),
        the editor pushes the processor's bands back to the sphere.

  ==============================================================================
*/

#include <algorithm>
#include <cmath>
#include "plugin_processor.h"
#include "plugin_editor.h"
#include "host_window.h"
#include "../ui/theme.h"

namespace threedq
{

namespace
{
constexpr float degreesPerRadian = 180.0f / pi;
const juce::Identifier presetNameProperty ("presetName");

int slopeIndexFromDb (int slope)
{
    // Nearest available slope.
    int best = 0;
    for (size_t i = 0; i < cutSlopes.size(); ++i)
        if (std::abs (cutSlopes[i] - slope) < std::abs (cutSlopes[(size_t) best] - slope))
            best = (int) i;
    return best;
}
}

namespace
{
juce::String formatPlaybackTime (double seconds)
{
    if (! std::isfinite (seconds) || seconds < 0.0)
        seconds = 0.0;

    const auto totalSeconds = (juce::int64) std::floor (seconds);
    const auto hours = totalSeconds / 3600;
    const auto minutes = (totalSeconds / 60) % 60;
    const auto remainder = totalSeconds % 60;

    if (hours > 0)
        return juce::String (hours) + ":" + juce::String (minutes).paddedLeft ('0', 2) + ":" + juce::String (remainder).paddedLeft ('0', 2);

    return juce::String (totalSeconds / 60) + ":" + juce::String (remainder).paddedLeft ('0', 2);
}

class StandaloneAudioPlayerContent final : public juce::Component,
                                           private juce::Timer
{
public:
    explicit StandaloneAudioPlayerContent (ThreeDQProcessor& processor)
        : audioProcessor (processor)
    {
        setSize (620, 136);
        setWantsKeyboardFocus (true);

        const auto styleButton = [] (juce::TextButton& button)
        {
            button.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff242320));
            button.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff454136));
            button.setColour (juce::TextButton::textColourOffId, textColour);
            button.setColour (juce::TextButton::textColourOnId, accentColour);
            button.setWantsKeyboardFocus (true);
        };

        for (auto* button : { &loadButton, &playButton, &stopButton, &loopButton })
            styleButton (*button);

        loadButton.setTitle ("Load audio file");
        loadButton.setDescription ("Choose an audio file to audition through 3DQ.");
        loadButton.setTooltip ("Load an audio file to audition through 3DQ");
        playButton.setTitle ("Play test audio");
        playButton.setDescription ("Play or pause the loaded audio file.");
        stopButton.setTitle ("Stop test audio");
        stopButton.setDescription ("Stop playback and return to the start.");
        loopButton.setTitle ("Loop test audio");
        loopButton.setDescription ("Repeat the loaded audio file.");
        loopButton.setClickingTogglesState (true);

        loadButton.onClick = [this] { chooseAudioFile(); };
        playButton.onClick = [this]
        {
            if (! audioProcessor.isTestAudioLoaded())
                return;

            if (audioProcessor.isTestAudioPlaying())
                audioProcessor.pauseTestAudio();
            else
                audioProcessor.playTestAudio();

            refreshFromProcessor();
        };
        stopButton.onClick = [this]
        {
            audioProcessor.stopTestAudio();
            refreshFromProcessor();
        };
        loopButton.onClick = [this]
        {
            audioProcessor.setTestAudioLooping (loopButton.getToggleState());
        };

        fileNameLabel.setFont (uiFont (14.0f, true));
        fileNameLabel.setColour (juce::Label::textColourId, textColour);
        fileNameLabel.setJustificationType (juce::Justification::centredLeft);
        fileNameLabel.setTitle ("Loaded audio file");
        fileNameLabel.setDescription ("The file currently being played through the effect.");
        fileNameLabel.setText ("No audio loaded", juce::dontSendNotification);

        timeLabel.setFont (uiFont (11.0f));
        timeLabel.setColour (juce::Label::textColourId, warmGrey.brighter (0.3f));
        timeLabel.setJustificationType (juce::Justification::centredRight);
        timeLabel.setTitle ("Playback time");
        timeLabel.setDescription ("Current position and total duration.");
        timeLabel.setText ("0:00 / 0:00", juce::dontSendNotification);

        seekSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        seekSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        seekSlider.setColour (juce::Slider::trackColourId, warmGrey.withAlpha (0.82f));
        seekSlider.setColour (juce::Slider::thumbColourId, accentColour);
        seekSlider.setColour (juce::Slider::backgroundColourId, juce::Colour (0xff292824));
        seekSlider.setTitle ("Seek through audio");
        seekSlider.setDescription ("Move the playhead to another position in the loaded audio.");
        seekSlider.setTooltip ("Playback position");
        seekSlider.setRange (0.0, 1.0, 0.01);
        seekSlider.setEnabled (false);
        seekSlider.setWantsKeyboardFocus (true);
        seekSlider.onValueChange = [this]
        {
            if (! updatingFromProcessor && audioProcessor.isTestAudioLoaded())
                audioProcessor.seekTestAudio (seekSlider.getValue());
        };

        playerVolumeLabel.setFont (uiFont (11.0f, true));
        playerVolumeLabel.setColour (juce::Label::textColourId, warmGrey.brighter (0.3f));
        playerVolumeLabel.setJustificationType (juce::Justification::centredLeft);
        playerVolumeLabel.setTitle ("Player volume");
        playerVolumeLabel.setDescription ("Adjust the preview player's listening level. Zero is silent; this does not change the EQ output trim.");
        playerVolumeLabel.setText ("Player volume", juce::dontSendNotification);

        playerVolumeSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        playerVolumeSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        playerVolumeSlider.setColour (juce::Slider::trackColourId, warmGrey.withAlpha (0.82f));
        playerVolumeSlider.setColour (juce::Slider::thumbColourId, accentColour);
        playerVolumeSlider.setColour (juce::Slider::backgroundColourId, juce::Colour (0xff292824));
        playerVolumeSlider.setRange (0.0, 1.0, 0.01);
        playerVolumeSlider.setValue (1.0, juce::dontSendNotification);
        playerVolumeSlider.setTitle ("Player volume");
        playerVolumeSlider.setDescription ("Set the preview output level from zero, silent, to one, full level. This is independent of the EQ output trim.");
        playerVolumeSlider.setTooltip ("Player volume: 0% is silent; 100% is full level");
        playerVolumeSlider.setWantsKeyboardFocus (true);
        playerVolumeSlider.onValueChange = [this]
        {
            const auto gain = (float) playerVolumeSlider.getValue();
            audioProcessor.setTestAudioOutputGain (gain);
            playerVolumeValueLabel.setText (juce::String (juce::roundToInt (gain * 100.0f)) + "%", juce::dontSendNotification);
        };

        playerVolumeValueLabel.setFont (uiFont (11.0f));
        playerVolumeValueLabel.setColour (juce::Label::textColourId, textColour);
        playerVolumeValueLabel.setJustificationType (juce::Justification::centredRight);
        playerVolumeValueLabel.setTitle ("Player volume percentage");
        playerVolumeValueLabel.setText ("100%", juce::dontSendNotification);
        audioProcessor.setTestAudioOutputGain (1.0f);

        addAndMakeVisible (fileNameLabel);
        addAndMakeVisible (loadButton);
        addAndMakeVisible (playButton);
        addAndMakeVisible (stopButton);
        addAndMakeVisible (loopButton);
        addAndMakeVisible (seekSlider);
        addAndMakeVisible (timeLabel);
        addAndMakeVisible (playerVolumeLabel);
        addAndMakeVisible (playerVolumeSlider);
        addAndMakeVisible (playerVolumeValueLabel);

        refreshFromProcessor();
        startTimerHz (30);
    }

    void paint (juce::Graphics& g) override
    {
        g.setGradientFill (juce::ColourGradient::vertical (juce::Colour (0xff20201e), 0.0f,
                                                           juce::Colour (0xff151514), (float) getHeight()));
        g.fillAll();
        g.setColour (warmGrey.withAlpha (0.28f));
        g.fillRect (0, 0, getWidth(), 1);
        g.setColour (accentColour.withAlpha (0.68f));
        g.fillRoundedRectangle (12.0f, 17.0f, 2.0f, 15.0f, 1.0f);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced (16, 10);
        fileNameLabel.setBounds (area.removeFromTop (26).withTrimmedLeft (5));
        area.removeFromTop (16);

        auto row = area.removeFromTop (38);
        loadButton.setBounds (row.removeFromLeft (76));
        row.removeFromLeft (8);
        playButton.setBounds (row.removeFromLeft (64));
        row.removeFromLeft (8);
        stopButton.setBounds (row.removeFromLeft (56));
        row.removeFromLeft (8);
        loopButton.setBounds (row.removeFromLeft (64));
        row.removeFromLeft (10);
        timeLabel.setBounds (row.removeFromRight (86));
        row.removeFromRight (8);
        seekSlider.setBounds (row);

        area.removeFromTop (9);
        auto volumeRow = area.withHeight (24);
        playerVolumeLabel.setBounds (volumeRow.removeFromLeft (112));
        volumeRow.removeFromLeft (8);
        playerVolumeValueLabel.setBounds (volumeRow.removeFromRight (48));
        volumeRow.removeFromRight (10);
        playerVolumeSlider.setBounds (volumeRow);
    }

private:
    void chooseAudioFile()
    {
        audioFileChooser = std::make_unique<juce::FileChooser> ("Load audio to audition through 3DQ", juce::File(), "*");
        audioFileChooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                                       [safeThis = juce::Component::SafePointer<StandaloneAudioPlayerContent> (this)] (const juce::FileChooser& chooser)
        {
            if (safeThis == nullptr)
                return;

            const auto file = chooser.getResult();
            if (! file.existsAsFile())
                return;

            const auto result = safeThis->audioProcessor.loadTestAudioFile (file);
            if (! result.wasOk())
            {
                const auto currentFile = safeThis->audioProcessor.getTestAudioName();
                if (currentFile.isNotEmpty())
                    safeThis->fileNameLabel.setText (currentFile, juce::dontSendNotification);
                else
                    safeThis->fileNameLabel.setText ("Could not load audio", juce::dontSendNotification);
                safeThis->fileNameLabel.setTooltip (result.getErrorMessage());
                return;
            }

            safeThis->refreshFromProcessor();
        });
    }

    void refreshFromProcessor()
    {
        const bool loaded = audioProcessor.isTestAudioLoaded();
        const auto name = loaded ? audioProcessor.getTestAudioName() : juce::String();
        const auto duration = loaded ? std::max (0.0, audioProcessor.getTestAudioDurationSeconds()) : 0.0;
        const auto position = loaded ? std::clamp (audioProcessor.getTestAudioPositionSeconds(), 0.0, duration) : 0.0;

        if (name != lastDisplayedName || (! loaded && lastDisplayedName.isNotEmpty()))
        {
            lastDisplayedName = name;
            fileNameLabel.setText (loaded ? name : "No audio loaded", juce::dontSendNotification);
            fileNameLabel.setTooltip (loaded ? name : "Load an audio file to audition through 3DQ");
        }

        const bool playing = audioProcessor.isTestAudioPlaying();
        playButton.setButtonText (playing ? "Pause" : "Play");
        playButton.setTitle (playing ? "Pause test audio" : "Play test audio");
        playButton.setEnabled (loaded);
        stopButton.setEnabled (loaded);
        loopButton.setEnabled (loaded);
        seekSlider.setEnabled (loaded && duration > 0.0);

        updatingFromProcessor = true;
        if (std::abs (duration - displayedDuration) > 0.001)
        {
            displayedDuration = duration;
            seekSlider.setRange (0.0, std::max (duration, 0.01), 0.01);
        }
        if (! seekSlider.isMouseButtonDown())
            seekSlider.setValue (position, juce::dontSendNotification);
        updatingFromProcessor = false;

        timeLabel.setText (formatPlaybackTime (position) + " / " + formatPlaybackTime (duration), juce::dontSendNotification);
    }

    void timerCallback() override
    {
        refreshFromProcessor();
    }

    ThreeDQProcessor& audioProcessor;
    juce::TextButton loadButton { "Load" }, playButton { "Play" }, stopButton { "Stop" }, loopButton { "Loop" };
    juce::Label fileNameLabel, timeLabel, playerVolumeLabel, playerVolumeValueLabel;
    juce::Slider seekSlider, playerVolumeSlider;
    std::unique_ptr<juce::FileChooser> audioFileChooser;
    juce::String lastDisplayedName;
    double displayedDuration = -1.0;
    bool updatingFromProcessor = false;
};
}

class StandaloneAudioPlayerWindow final : public juce::DocumentWindow
{
public:
    StandaloneAudioPlayerWindow (ThreeDQEditor& owner, ThreeDQProcessor& processor)
        : juce::DocumentWindow ("3DQ Audio Player", graphite, juce::DocumentWindow::closeButton)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (new StandaloneAudioPlayerContent (processor), true);
        setResizable (false, false);
        centreAroundComponent (&owner, 620, 136);
        setVisible (true);
        toFront (true);
    }

    void showAndActivate()
    {
        setVisible (true);
        toFront (true);
    }

    void closeButtonPressed() override
    {
        setVisible (false);
    }
};

//==============================================================================
ThreeDQEditor::ThreeDQEditor (ThreeDQProcessor& p)
    : AudioProcessorEditor (&p),
      audioProcessor (p)
{
    sphereView.onBandsEdited = [this] (const BandSet& bands) { bandsEditedOnSphere (bands); };
    sphereView.onPresetCommand = [this] (PresetCommand command, int preset) { handlePresetCommand (command, preset); };
    sphereView.readLiveAudio = [this] (SphereView::LiveAudio& live) { readLiveAudio (live); };
    sphereView.onSoloChanged = [this] (int band) { audioProcessor.setSoloBand (band); };
    const auto trimID = [] (int which) { return which == 0 ? ThreeDQProcessor::inputGainID : ThreeDQProcessor::outputGainID; };
    sphereView.getTrimGain = [this, trimID] (int which) { return audioProcessor.state.getRawParameterValue (trimID (which))->load(); };
    sphereView.onTrimGainEdited = [this, trimID] (int which, float db)
    {
        auto* param = audioProcessor.state.getParameter (trimID (which));
        param->setValueNotifyingHost (param->convertTo0to1 (db));
    };
    sphereView.onTrimGainGesture = [this, trimID] (int which, bool starting)
    {
        auto* param = audioProcessor.state.getParameter (trimID (which));
        starting ? param->beginChangeGesture() : param->endChangeGesture();
    };
    sphereView.setBands (getBandsFromProcessor());
    audioProcessor.presets.syncFromHost (getBandsFromProcessor(), sessionPresetName());
    updatePresetBar();
    addAndMakeVisible (sphereView);

    for (int i = 0; i < maxBands; ++i)
    {
        const auto ids = ThreeDQProcessor::getBandParamIDs (i);
        for (const auto& id : ids.all())
            audioProcessor.state.addParameterListener (id, this);
    }

    startTimerHz (timerHz);

    setResizable (true, true);
    setResizeLimits (minimumWidth, minimumHeight, 8192, 8192); // the band panel needs this much room
    setSize (520, 520);

    if (audioProcessor.wrapperType == juce::AudioProcessor::wrapperType_Standalone)
    {
        const juce::Component::SafePointer<ThreeDQEditor> safeThis (this);
        juce::MessageManager::callAsync ([safeThis]
        {
            if (safeThis != nullptr && safeThis->audioPlayerWindow == nullptr)
                safeThis->audioPlayerWindow = std::make_unique<StandaloneAudioPlayerWindow> (*safeThis, safeThis->audioProcessor);
        });
    }
}

ThreeDQEditor::~ThreeDQEditor()
{
    audioPlayerWindow.reset();

    // Solo is only for while you're looking at it: the track must not stay filtered.
    audioProcessor.setSoloBand (-1);

    for (int i = 0; i < maxBands; ++i)
    {
        const auto ids = ThreeDQProcessor::getBandParamIDs (i);
        for (const auto& id : ids.all())
            audioProcessor.state.removeParameterListener (id, this);
    }
}

//==============================================================================
ThreeDQEditor::DialogLook::DialogLook()
{
    const juce::Colour field (0xff1a1a18), line (0xff34332f);

    setColour (juce::AlertWindow::backgroundColourId, graphite);
    setColour (juce::AlertWindow::textColourId, textColour);
    setColour (juce::AlertWindow::outlineColourId, warmGrey.withAlpha (0.45f));
    setColour (juce::TextEditor::backgroundColourId, field);
    setColour (juce::TextEditor::textColourId, textColour);
    setColour (juce::TextEditor::outlineColourId, line);
    setColour (juce::TextEditor::focusedOutlineColourId, warmGrey);
    setColour (juce::TextEditor::highlightColourId, warmGrey.withAlpha (0.4f));
    setColour (juce::CaretComponent::caretColourId, textColour);
    setColour (juce::TextButton::buttonColourId, field);
    setColour (juce::TextButton::buttonOnColourId, line);
    setColour (juce::TextButton::textColourOffId, textColour);
    setColour (juce::TextButton::textColourOnId, textColour);
    setColour (juce::ComboBox::outlineColourId, line);
}

void ThreeDQEditor::bandsEditedOnSphere (const BandSet& bands)
{
    applyBandsFromSphere (bands);
    audioProcessor.presets.edited (bands);
    updatePresetBar();
}

juce::String ThreeDQEditor::sessionPresetName() const
{
    return audioProcessor.state.state.getProperty (presetNameProperty).toString();
}

void ThreeDQEditor::updatePresetBar()
{
    audioProcessor.state.state.setProperty (presetNameProperty, audioProcessor.presets.name(), nullptr);
    sphereView.setPresetInfo (audioProcessor.presets.info());
}

void ThreeDQEditor::showPresetBankBands()
{
    applyBandsFromSphere (audioProcessor.presets.bands());
    sphereView.showNewBands (audioProcessor.presets.bands());
    updatePresetBar();
}

void ThreeDQEditor::handlePresetCommand (PresetCommand command, int preset)
{
    auto& bank = audioProcessor.presets;
    const auto loaded = [this] (bool ok)
    {
        if (ok)
            showPresetBankBands();
        else
            showPresetError ("That preset couldn't be read.");
    };

    switch (command)
    {
        case PresetCommand::undo:      if (bank.undo()) showPresetBankBands(); break;
        case PresetCommand::redo:      if (bank.redo()) showPresetBankBands(); break;
        case PresetCommand::toggleAB:  bank.toggleAB(); showPresetBankBands(); break;
        case PresetCommand::copyAB:    bank.copyToOtherSlot(); updatePresetBar(); break;
        case PresetCommand::previous:  loaded (bank.step (-1)); break;
        case PresetCommand::next:      loaded (bank.step (1)); break;
        case PresetCommand::refresh:   bank.rescan(); updatePresetBar(); break;
        case PresetCommand::load:      loaded (bank.load (preset)); break;
        case PresetCommand::saveAs:    askToSaveAs(); break;
        case PresetCommand::save:
            if (! bank.save())
                showPresetError ("That preset couldn't be saved.");
            updatePresetBar();
            break;
        case PresetCommand::remove:
            if (! bank.remove (preset))
                showPresetError ("That preset couldn't be moved to the trash.");
            updatePresetBar();
            break;
    }
}

void ThreeDQEditor::askToSaveAs()
{
    const auto current = audioProcessor.presets.name();
    const auto suggestion = PresetBank::isReservedName (current) ? juce::String ("New preset") : current;

    showPresetDialog ("Save preset", {}, suggestion, "Save", [this] (const juce::String& entered)
    {
        const auto name = PresetBank::legalName (entered);

        if (name.isEmpty())
            return;

        if (PresetBank::isReservedName (name))
        {
            showPresetError ("\"" + name + "\" is the built-in preset. Choose another name.");
            return;
        }

        if (audioProcessor.presets.exists (name))
            showPresetDialog ("Replace preset?", "\"" + name + "\" already exists.", {}, "Replace", [this, name] (const juce::String&) { saveUnderName (name); });
        else
            saveUnderName (name);
    });
}

void ThreeDQEditor::saveUnderName (const juce::String& name)
{
    if (! audioProcessor.presets.saveAs (name))
        showPresetError ("That preset couldn't be saved.");

    updatePresetBar();
}

void ThreeDQEditor::showPresetDialog (const juce::String& title, const juce::String& message, const juce::String& initialText,
                                      const juce::String& confirmLabel, std::function<void (const juce::String&)> onConfirm)
{
    presetDialog = std::make_unique<juce::AlertWindow> (title, message, juce::MessageBoxIconType::NoIcon, this);
    presetDialog->setLookAndFeel (&dialogLook);
    presetDialog->setAlwaysOnTop (true);

    const bool asksForText = initialText.isNotEmpty();

    if (asksForText)
    {
        presetDialog->addTextEditor ("name", initialText);
        presetDialog->getTextEditor ("name")->selectAll();
    }

    presetDialog->addButton (confirmLabel, 1, juce::KeyPress (juce::KeyPress::returnKey));
    presetDialog->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    presetDialog->enterModalState (true, juce::ModalCallbackFunction::create (
        [safeThis = juce::Component::SafePointer (this), asksForText, onConfirm = std::move (onConfirm)] (int result)
        {
            if (safeThis == nullptr)
                return;

            const auto text = asksForText ? safeThis->presetDialog->getTextEditorContents ("name") : juce::String();
            safeThis->presetDialog.reset();

            if (result == 1)
                onConfirm (text);
        }), false);
}

void ThreeDQEditor::showPresetError (const juce::String& message)
{
    showPresetDialog ("3DQ", message, {}, "OK", [] (const juce::String&) {});
}

//==============================================================================
void ThreeDQEditor::applyBandsFromSphere (const BandSet& bands)
{
    applyingSphereEdit = true;
    const juce::ScopeGuard resetFlag { [this] { applyingSphereEdit = false; } };

    std::array<const Band*, maxBands> bySlot {};
    for (const auto& b : bands)
        if (b.id >= 0 && b.id < maxBands)
            bySlot[(size_t) b.id] = &b;

    auto set = [this] (const juce::String& id, float value)
    {
        if (auto* param = audioProcessor.state.getParameter (id))
        {
            const auto normalised = param->convertTo0to1 (value);
            if (std::abs (param->getValue() - normalised) > 1.0e-6f)
                param->setValueNotifyingHost (normalised);
        }
    };

    for (int slot = 0; slot < maxBands; ++slot)
    {
        const auto ids = ThreeDQProcessor::getBandParamIDs (slot);

        if (const auto* b = bySlot[(size_t) slot])
        {
            set (ids.freq, latToFreq (b->lat));
            set (ids.gain, b->gainDb);
            set (ids.q, b->q);
            set (ids.pos, b->lon * degreesPerRadian);
            set (ids.mute, b->muted ? 1.0f : 0.0f);
            set (ids.range, b->range);
            set (ids.threshold, b->threshold);
            set (ids.type, (float) (int) b->type);
            set (ids.slope, (float) slopeIndexFromDb (b->slope));
            set (ids.stereo, b->stereo ? 1.0f : 0.0f);
            set (ids.sidechain, b->externalSidechain ? 1.0f : 0.0f);
            set (ids.attack, b->attackMs);
            set (ids.release, b->releaseMs);
            set (ids.ratio, b->ratio);
            set (ids.enabled, 1.0f);
        }
        else
        {
            set (ids.enabled, 0.0f);
            set (ids.mute, 0.0f);
            set (ids.range, 0.0f);
            set (ids.type, 0.0f);
            set (ids.sidechain, 0.0f);
            set (ids.attack, defaultAttackMs);
            set (ids.release, defaultReleaseMs);
            set (ids.ratio, defaultRatio);
        }
    }
}

BandSet ThreeDQEditor::getBandsFromProcessor() const
{
    BandSet result;

    for (int slot = 0; slot < maxBands; ++slot)
    {
        const auto p = audioProcessor.getBandParams (slot);
        if (! p.enabled)
            continue;

        Band b;
        b.id = slot;
        b.lat = freqToLat (p.freq);
        b.lon = p.posDeg / degreesPerRadian;
        b.gainDb = p.gainDb;
        b.q = p.q;
        b.muted = audioProcessor.isBandMuted (slot);
        b.range = p.rangeDb;
        b.threshold = p.thresholdDb;
        b.type = p.type;
        b.slope = p.slopeDbPerOct;
        b.stereo = p.stereo;
        b.externalSidechain = p.externalSidechain;
        b.attackMs = p.attackMs;
        b.releaseMs = p.releaseMs;
        b.ratio = p.ratio;
        result.add (b);
    }

    return result;
}

void ThreeDQEditor::readLiveAudio (SphereView::LiveAudio& live)
{
    audioProcessor.copyRecentOutput (recentLeft.data(), recentRight.data(), StereoSpectrum::fftSize);
    live.spectrum = spectrum.analyse (recentLeft.data(), recentRight.data(), audioProcessor.getAnalysisSampleRate());
    audioProcessor.copyRecentInput (recentLeft.data(), recentRight.data(), StereoSpectrum::fftSize);
    live.input = inputSpectrum.analyse (recentLeft.data(), recentRight.data(), audioProcessor.getAnalysisSampleRate());

    // The meters: each channel's loudest sample since the last frame, at any
    // sample rate. The processor holds them while the window is closed, so the
    // first frame drops what built up and starts from now.
    if (! metersPrimed)
    {
        for (int ch = 0; ch < 2; ++ch)
        {
            audioProcessor.takeInputPeak (ch);
            audioProcessor.takeOutputPeak (ch);
        }
        metersPrimed = true;
    }

    const bool processing = audioProcessor.isProcessing();
    const auto toDb = [processing] (float peak)    { return processing ? juce::Decibels::gainToDecibels (peak, -120.0f) : -120.0f; };
    for (int ch = 0; ch < 2; ++ch)
    {
        live.inputPeakDb[(size_t) ch] = toDb (audioProcessor.takeInputPeak (ch));
        live.outputPeakDb[(size_t) ch] = toDb (audioProcessor.takeOutputPeak (ch));
    }

    live.trimGainDb = { audioProcessor.state.getRawParameterValue (ThreeDQProcessor::inputGainID)->load(),
                        audioProcessor.state.getRawParameterValue (ThreeDQProcessor::outputGainID)->load() };
    live.hasSidechain = audioProcessor.hasSidechainInput();
    if (live.hasSidechain)
    {
        audioProcessor.copyRecentSidechain (recentLeft.data(), recentRight.data(), StereoSpectrum::fftSize);
        live.sidechain = sidechainSpectrum.analyse (recentLeft.data(), recentRight.data(), audioProcessor.getAnalysisSampleRate());
    }

    for (int i = 0; i < maxBands; ++i)
    {
        live.gainDb[(size_t) i]  = audioProcessor.getLiveGainDb (i);
        live.levelDb[(size_t) i] = audioProcessor.getLiveLevelDb (i);
    }
}

void ThreeDQEditor::parameterChanged (const juce::String&, float)
{
    // May arrive on the audio thread (host automation); just flag it.
    if (! applyingSphereEdit)
        hostChangedBands = true;
}

void ThreeDQEditor::timerCallback()
{
    if (const auto& track = audioProcessor.getTrackProperties();
        ! trackShown || track.name != shownTrackName || track.colourARGB != shownTrackColour)
    {
        shownTrackName = track.name;
        shownTrackColour = track.colourARGB;
        trackShown = true;
        sphereView.setTrack (track.name.value_or (juce::String()), SphereView::hostTrackColour (track.colourARGB));
    }

    auto& bank = audioProcessor.presets;
    const auto sessionName = sessionPresetName();

    if (hostChangedBands.exchange (false) || (sessionName.isNotEmpty() && sessionName != bank.name()))
    {
        const auto bands = getBandsFromProcessor();
        sphereView.setBands (bands);
        bank.syncFromHost (bands, sessionName);
        updatePresetBar();
    }

    // A few times a second, so the window comes back promptly if it's dragged too small.
    if (++hostWindowTicks >= timerHz / 3)
    {
        hostWindowTicks = 0;

        if (auto* peer = getPeer(); peer != nullptr && juce::PluginHostType().isReaper())
        {
            const auto scale = peer->getPlatformScaleFactor();
            keepHostWindowLargeEnough (peer->getNativeHandle(), juce::roundToInt (minimumWidth * scale), juce::roundToInt (minimumHeight * scale));
        }
    }
}

//==============================================================================
void ThreeDQEditor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff111110));
}

void ThreeDQEditor::resized()
{
    sphereView.setBounds (getLocalBounds());
}

} // namespace threedq
