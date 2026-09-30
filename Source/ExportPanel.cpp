#include "ExportPanel.h"
#include "LyricLookAndFeel.h"

namespace
{
struct ExportLayout
{
    juce::Rectangle<int> content;
    juce::Rectangle<int> header;
    juce::Rectangle<int> workflow;
    juce::Rectangle<int> settings;
    juce::Rectangle<int> checklist; // Beside the settings when there is room.
    juce::Rectangle<int> footer;
    bool compact = false;
};

ExportLayout makeExportLayout(juce::Rectangle<int> bounds)
{
    ExportLayout result;
    const int horizontalMargin = bounds.getWidth() < 820 ? 16 : 30;
    const int verticalMargin = bounds.getHeight() < 680 ? 14 : 24;
    auto available = bounds.reduced(horizontalMargin, verticalMargin);

    result.content = available.withSizeKeepingCentre(juce::jmin(960, available.getWidth()),
                                                     juce::jmin(680, available.getHeight()));
    result.compact = result.content.getHeight() < 650;

    auto remaining = result.content;
    const int gap = result.compact ? 10 : 14;
    result.header = remaining.removeFromTop(result.compact ? 62 : 72);
    remaining.removeFromTop(gap);
    result.workflow = remaining.removeFromTop(result.compact ? 104 : 116);
    remaining.removeFromTop(gap);
    result.footer = remaining.removeFromBottom(result.compact ? 44 : 46);
    remaining.removeFromBottom(gap);
    if (remaining.getWidth() >= 860)
    {
        result.checklist = remaining.removeFromRight(juce::jmin(340, remaining.getWidth() / 3));
        remaining.removeFromRight(gap);
    }
    result.settings = remaining;
    return result;
}

juce::Colour stateColourFor(VideoExporter::State state)
{
    switch (state)
    {
        case VideoExporter::State::armed:      return LyricTheme::warning;
        case VideoExporter::State::capturing:  return LyricTheme::accentBlue;
        case VideoExporter::State::finalizing: return LyricTheme::accent;
        case VideoExporter::State::complete:   return LyricTheme::success;
        case VideoExporter::State::error:      return LyricTheme::danger;
        case VideoExporter::State::idle:       return LyricTheme::accent;
    }
    return LyricTheme::accent;
}

struct StepState
{
    int active = 0;
    int completed = 0;
};

StepState getStepState(VideoExporter::State state)
{
    switch (state)
    {
        case VideoExporter::State::armed:
        case VideoExporter::State::capturing:  return { 1, 1 };
        case VideoExporter::State::finalizing: return { 2, 2 };
        case VideoExporter::State::complete:   return { 2, 3 };
        case VideoExporter::State::error:
        case VideoExporter::State::idle:       return { 0, 0 };
    }
    return {};
}
}

ExportPanel::ExportPanel() : progressBar(progressValue)
{
    auto configureLabel = [this](juce::Label& label, const juce::String& text,
                                 float size, juce::Colour colour,
                                 juce::Justification justification = juce::Justification::centredLeft)
    {
        addAndMakeVisible(label);
        label.setText(text, juce::dontSendNotification);
        label.setColour(juce::Label::textColourId, colour);
        label.setFont(juce::FontOptions(size));
        label.setJustificationType(justification);
    };

    configureLabel(titleLabel, "Export video", 25.0f, LyricTheme::text,
                   juce::Justification::centred);
    titleLabel.setFont(juce::Font(juce::FontOptions(25.0f, juce::Font::bold)));
    configureLabel(subtitleLabel,
                   AppMode::pick("Render video from the same offline pass as your DAW bounce.",
                                 "Render the video of the whole song."),
                   12.5f, LyricTheme::muted, juce::Justification::centred);

    configureLabel(stateLabel, AppMode::pick("Ready to arm", "Ready"), 12.0f, LyricTheme::accent);
    stateLabel.setFont(juce::Font(juce::FontOptions(12.0f, juce::Font::bold)));
    configureLabel(stateDetailLabel,
                   AppMode::pick("Choose settings, arm export, then bounce your song in the DAW.",
                                 "Choose settings, then export."),
                   12.0f, LyricTheme::muted);
    stateDetailLabel.setMinimumHorizontalScale(0.74f);
    configureLabel(settingsSummary, {}, 11.0f, LyricTheme::muted,
                   juce::Justification::centredRight);
    settingsSummary.setTitle("Output video summary");
    addAndMakeVisible(qualityHint);
    qualityHint.setDefaultText(
        "Higher resolution and frame rate take longer to render. Preview quality does not affect export.");

    auto configureFieldLabel = [&configureLabel](juce::Label& label, const juce::String& text)
    {
        configureLabel(label, text, 11.5f, LyricTheme::muted);
    };
    configureFieldLabel(resolutionLabel, "Resolution");
    configureFieldLabel(fpsLabel, "Frame rate");
    configureFieldLabel(bitrateLabel, "Video bitrate");
    configureFieldLabel(formatLabel, "Format");
    configureFieldLabel(cpuLabel, "Render Effort");
    configureFieldLabel(outputLabel, "Destination");
    configureFieldLabel(customResLabel, "Width  /  Height");
    customResLabel.setFont(juce::FontOptions(10.5f));

    auto configureCombo = [this](juce::ComboBox& box)
    {
        addAndMakeVisible(box);
        box.setColour(juce::ComboBox::backgroundColourId, LyricTheme::raised);
        box.setColour(juce::ComboBox::textColourId, LyricTheme::text);
        box.setColour(juce::ComboBox::arrowColourId, LyricTheme::accent);
        box.setColour(juce::ComboBox::outlineColourId, LyricTheme::border);
    };

    configureCombo(resolutionBox);
    resolutionBox.setTitle("Video resolution");
    for (const auto& size : FrameFormats::exportSizes(FrameFormat::landscape))
        resolutionBox.addItem(size.label, resolutionBox.getNumItems() + 1);
    resolutionBox.addItem("Custom", 5);
    resolutionBox.setSelectedId(2, juce::dontSendNotification);
    resolutionBox.setTooltip(juce::String("Choose the exported video size. Full HD is a useful starting point for most ") + (Edition::lyrics ? "lyric videos." : "videos."));

    configureCombo(fpsBox);
    fpsBox.setTitle("Video frame rate");
    fpsBox.addItem("24 fps", 1);
    fpsBox.addItem("30 fps", 2);
    fpsBox.addItem("60 fps", 3);
    fpsBox.setSelectedId(2, juce::dontSendNotification);
    fpsBox.setTooltip("30 fps balances smooth movement and render time. 60 fps renders twice as many frames.");

    configureCombo(formatBox);
    formatBox.setTitle("Video format");
    formatBox.addItem("MP4  -  H.264", 1);
    formatBox.addItem("MOV  -  H.264", 2);
    // Transparent background: ProRes 4444 carries an alpha channel (H.264 cannot).
    formatBox.addItem("MOV  -  ProRes 4444, transparent (glow)", 3);
    formatBox.addItem("MOV  -  ProRes 4444, transparent (keyed)", 4);
    formatBox.setTooltip("MP4 and MOV H.264 have a solid background. The ProRes 4444 choices export an alpha channel: "
                         "\"glow\" makes it from brightness (for looks on a dark background: the light lays over your footage), "
                         "\"keyed\" removes the background colour (paper and material looks). Every video editor and compositor reads ProRes 4444. "
                         "These files are large, and the bitrate does not apply.");
    formatBox.setSelectedId(1, juce::dontSendNotification);

    auto configureEditor = [this](juce::TextEditor& editor)
    {
        addAndMakeVisible(editor);
        editor.setMultiLine(false);
        editor.setReturnKeyStartsNewLine(false);
        editor.setColour(juce::TextEditor::textColourId, LyricTheme::text);
        editor.setColour(juce::TextEditor::backgroundColourId, LyricTheme::raised);
        editor.setColour(juce::TextEditor::outlineColourId, LyricTheme::border);
        editor.setColour(juce::TextEditor::focusedOutlineColourId, LyricTheme::accent);
        editor.setColour(juce::TextEditor::highlightColourId, LyricTheme::accent.withAlpha(0.3f));
        editor.setFont(juce::FontOptions(12.0f));
        editor.setIndents(10, 0);
        editor.setJustification(juce::Justification::centredLeft);
    };

    configureEditor(customWidth);
    customWidth.setTitle("Custom video width in pixels");
    customWidth.setText("1920", false);
    customWidth.setInputRestrictions(5, "0123456789");
    configureEditor(customHeight);
    customHeight.setTitle("Custom video height in pixels");
    customHeight.setText("1080", false);
    customHeight.setInputRestrictions(5, "0123456789");
    configureEditor(outputPath);
    outputPath.setTitle("Video destination");
    outputPath.setTextToShowWhenEmpty("Choose where to save the finished video", LyricTheme::subtle);
    outputPath.setTooltip(juce::String(Edition::productName)
                          + AppMode::pick(" writes the finished video to this location after the DAW bounce.",
                                          " writes the finished video to this location."));

    auto configureSlider = [this](juce::Slider& slider, double minimum,
                                  double maximum, double interval, double initial)
    {
        addAndMakeVisible(slider);
        slider.setRange(minimum, maximum, interval);
        slider.setValue(initial, juce::dontSendNotification);
        slider.setSliderStyle(juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 72, 28);
        slider.setColour(juce::Slider::trackColourId, LyricTheme::accent);
        slider.setColour(juce::Slider::thumbColourId, LyricTheme::text);
        slider.setColour(juce::Slider::textBoxTextColourId, LyricTheme::text);
        slider.setColour(juce::Slider::textBoxBackgroundColourId, LyricTheme::raised);
        slider.setColour(juce::Slider::textBoxOutlineColourId, LyricTheme::border);
    };

    configureSlider(bitrateSlider, 1.0, 100.0, 0.5, 20.0);
    bitrateSlider.setTitle("Video bitrate in megabits per second");
    bitrateSlider.setTooltip("Higher bitrate keeps more image detail and creates larger files. 20 Mbps is a useful starting point for Full HD.");
    bitrateSlider.setTextValueSuffix(" Mbps");
    configureSlider(cpuSlider, 10.0, 100.0, 10.0, 100.0);
    cpuSlider.setTitle("Render Effort percentage");
    cpuSlider.setTextValueSuffix(" %");
    cpuSlider.setTooltip(AppMode::pick("Higher values finish the DAW bounce sooner, while using more CPU.",
                                       "Higher values finish the export sooner, while using more CPU."));

    addChildComponent(hardwareToggle);
    hardwareToggle.setColour(juce::ToggleButton::textColourId, LyricTheme::text);
    hardwareToggle.setColour(juce::ToggleButton::tickColourId, LyricTheme::accent);
    hardwareToggle.setColour(juce::ToggleButton::tickDisabledColourId, LyricTheme::subtle);
    hardwareToggle.setTooltip("Encode the video on the graphics card (NVIDIA NVENC or AMD AMF): much faster, and it leaves "
                              "the CPU free to render. Without a supported card, or if it fails to start, the CPU encodes.");
    hardwareToggle.setEnabled(false);
    addChildComponent(hardwareStatus);
    hardwareStatus.setColour(juce::Label::textColourId, LyricTheme::muted);
    hardwareStatus.setFont(juce::FontOptions(11.0f));
    hardwareStatus.setText("Looking for a GPU video encoder...", juce::dontSendNotification);
    if (!VideoExporter::hardwareEncoderCandidates().isEmpty())
    {
        hardwareToggle.setVisible(true);
        hardwareStatus.setVisible(true);
        VideoExporter::hardwareProbeFinished(); // Starts the probe in the background.
    }

    addAndMakeVisible(browseButton);
    browseButton.setButtonText("Choose file");
    browseButton.setColour(juce::TextButton::buttonColourId, LyricTheme::elevated);
    browseButton.setColour(juce::TextButton::textColourOffId, LyricTheme::text);
    browseButton.onClick = [this] { chooseDestination(); };

    addAndMakeVisible(backButton);
    backButton.setButtonText("Back to editor");
    backButton.setColour(juce::TextButton::buttonColourId, LyricTheme::raised);
    backButton.setColour(juce::TextButton::textColourOffId, LyricTheme::muted);
    backButton.onClick = [this]
    {
        if (onBack)
            onBack();
    };

    addAndMakeVisible(armButton);
    armButton.setColour(juce::TextButton::buttonColourId, LyricTheme::accent);
    armButton.setColour(juce::TextButton::textColourOffId, LyricTheme::canvas);
    armButton.onClick = [this]
    {
        if (processorPtr != nullptr && processorPtr->isExporting())
        {
            processorPtr->requestExportCancel();
            stateDetailLabel.setText(app() ? "Cancelling..." : "Stopping safely...", juce::dontSendNotification);
        }
        else
        {
            armExport();
        }
    };

    addChildComponent(playButton);
    playButton.setColour(juce::TextButton::buttonColourId, LyricTheme::raised);
    playButton.setColour(juce::TextButton::textColourOffId, LyricTheme::text);
    playButton.setTooltip("Open the finished video in your video player");
    playButton.onClick = [this]
    {
        const juce::File output(completedOutputPath);
        if (output.existsAsFile()) output.startAsProcess();
    };

   #if ! JUCE_MAC
    showInFinderButton.setButtonText("Show in Explorer");
   #endif
    addAndMakeVisible(showInFinderButton);
    showInFinderButton.setColour(juce::TextButton::buttonColourId, LyricTheme::accent);
    showInFinderButton.setColour(juce::TextButton::textColourOffId, LyricTheme::canvas);
    showInFinderButton.onClick = [this] { showCompletedFile(); };
    showInFinderButton.setVisible(false);

    addAndMakeVisible(progressBar);
    progressBar.setColour(juce::ProgressBar::backgroundColourId, LyricTheme::borderSoft);
    progressBar.setColour(juce::ProgressBar::foregroundColourId, LyricTheme::accent);
    progressBar.setVisible(false);

    resolutionBox.onChange = [this]
    {
        const bool custom = resolutionBox.getSelectedId() == 5;
        customResLabel.setVisible(custom);
        customWidth.setVisible(custom);
        customHeight.setVisible(custom);
        updateSettingsSummary();
        resized();
        repaint();
    };

    formatBox.onChange = [this]
    {
        const auto extension = formatBox.getSelectedId() >= 2 ? ".mov" : ".mp4";
        auto path = outputPath.getText().trim();
        if (path.isEmpty())
        {
            outputPath.setText(createTimestampedOutputPath(extension), juce::dontSendNotification);
            return;
        }

        const auto currentExtension = juce::File(path).getFileExtension();
        if (currentExtension.equalsIgnoreCase(".mp4") || currentExtension.equalsIgnoreCase(".mov"))
            path = path.dropLastCharacters(currentExtension.length());
        outputPath.setText(path + extension, juce::dontSendNotification);
    };

    outputPath.setText(createTimestampedOutputPath(".mp4"), false);
    fpsBox.onChange = [this] { updateSettingsSummary(); };
    customWidth.onTextChange = [this] { updateSettingsSummary(); };
    customHeight.onTextChange = [this] { updateSettingsSummary(); };
    resolutionBox.onChange();
    startTimerHz(10);
}

ExportPanel::~ExportPanel()
{
    stopTimer();
    fileChooser.reset();
}

void ExportPanel::setExportData(const LookParams& params, double sampleRate)
{
    crtParams = params;
    audioSampleRate = sampleRate;
}

void ExportPanel::updateLook(const LookParams& params)
{
    crtParams = params;
}

void ExportPanel::setProcessor(LyricVSTAudioProcessor* processor)
{
    processorPtr = processor;
    if (processorPtr != nullptr)
    {
        const auto progress = processorPtr->getExportProgress();
        if (progress.outputPath.isNotEmpty())
            outputPath.setText(progress.outputPath, juce::dontSendNotification);
        updateStateDisplay(progress);
    }
}

bool ExportPanel::isExportActive() const
{
    return processorPtr != nullptr && processorPtr->isExporting();
}

void ExportPanel::paint(juce::Graphics& g)
{
    juce::ColourGradient background(LyricTheme::canvas.brighter(0.012f), 0.0f, 0.0f,
                                    LyricTheme::canvas, 0.0f, (float)getHeight(), false);
    g.setGradientFill(background);
    g.fillAll();

    const auto layout = makeExportLayout(getLocalBounds());

    auto drawSurface = [&g](juce::Rectangle<int> bounds)
    {
        g.setColour(LyricTheme::panel);
        g.fillRoundedRectangle(bounds.toFloat(), 12.0f);
        g.setColour(LyricTheme::borderSoft);
        g.drawRoundedRectangle(bounds.toFloat().reduced(0.5f), 12.0f, 1.0f);
    };
    drawSurface(layout.workflow);
    drawSurface(layout.settings);
    if (!layout.checklist.isEmpty())
    {
        drawSurface(layout.checklist);
        auto area = layout.checklist.reduced(18, 0);
        auto title = area.removeFromTop(layout.compact ? 43 : 48);
        g.setColour(LyricTheme::text);
        g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
        g.drawText(app() ? "Before you export" : "Before you bounce", title, juce::Justification::centredLeft, false);
        g.setColour(LyricTheme::borderSoft);
        g.drawHorizontalLine(title.getBottom(), (float)title.getX(), (float)title.getRight());
        area.removeFromTop(10);
        for (const auto& item : checklist)
        {
            const juce::Font font(juce::FontOptions(11.5f));
            juce::GlyphArrangement glyphs;
            glyphs.addJustifiedText(font, item.text, 0.0f, 0.0f, (float)area.getWidth() - 22.0f, juce::Justification::topLeft);
            const int lines = juce::jmax(1, juce::roundToInt(glyphs.getBoundingBox(0, -1, true).getHeight() / font.getHeight()));
            auto row = area.removeFromTop(lines * 15 + 9);
            if (row.getBottom() > layout.checklist.getBottom() - 8) break;
            const auto icon = juce::Rectangle<float>(12.0f, 12.0f).withPosition((float)row.getX(), (float)row.getY() + 1.5f);
            const auto colour = item.level == ChecklistItem::Level::ok ? LyricTheme::success
                              : item.level == ChecklistItem::Level::warning ? LyricTheme::warning : LyricTheme::subtle;
            g.setColour(colour.withAlpha(0.2f));
            g.fillEllipse(icon);
            g.setColour(colour);
            g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
            g.drawText(item.level == ChecklistItem::Level::ok ? juce::String::charToString(0x2713)
                       : item.level == ChecklistItem::Level::warning ? juce::String("!") : juce::String("i"),
                       icon, juce::Justification::centred, false);
            g.setColour(item.level == ChecklistItem::Level::warning ? LyricTheme::text : LyricTheme::muted);
            g.setFont(font);
            g.drawFittedText(item.text, row.withTrimmedLeft(20), juce::Justification::topLeft, lines, 1.0f);
        }
    }

    const auto stepState = getStepState(displayedState);
    const auto workflow = layout.workflow.reduced(layout.compact ? 18 : 24, 0);
    const int statusHeight = layout.compact ? 30 : 32;
    const auto stepsArea = workflow.withTrimmedBottom(statusHeight + 3);
    const float stepY = (float)stepsArea.getY() + (layout.compact ? 22.0f : 25.0f);
    const float firstX = (float)stepsArea.getX() + 50.0f;
    const float lastX = (float)stepsArea.getRight() - 50.0f;
    const float spacing = (lastX - firstX) * 0.5f;
    const juce::String titles[] = { app() ? "Settings" : "Arm", app() ? "Render" : "Bounce", "Deliver" };
    const juce::String details[] = {
        "Lock video settings",
        app() ? "Render the whole song" : "Run an offline DAW bounce",
        "Audio and video are joined"
    };

    for (int i = 0; i < 2; ++i)
    {
        const float x1 = firstX + spacing * (float)i + 13.0f;
        const float x2 = firstX + spacing * (float)(i + 1) - 13.0f;
        g.setColour(i < stepState.completed ? LyricTheme::success.withAlpha(0.78f)
                                            : LyricTheme::border);
        g.drawLine(x1, stepY, x2, stepY, 1.5f);
    }

    for (int i = 0; i < 3; ++i)
    {
        const float centreX = firstX + spacing * (float)i;
        const bool done = i < stepState.completed;
        const bool active = i == stepState.active && stepState.completed < 3;
        const auto stepColour = done ? LyricTheme::success
                                     : active ? stateColourFor(displayedState)
                                              : LyricTheme::subtle;

        g.setColour(done || active ? stepColour : LyricTheme::raised);
        g.fillEllipse(centreX - 11.0f, stepY - 11.0f, 22.0f, 22.0f);
        if (!done && !active)
        {
            g.setColour(LyricTheme::border);
            g.drawEllipse(centreX - 10.5f, stepY - 10.5f, 21.0f, 21.0f, 1.0f);
        }

        g.setColour(done || active ? LyricTheme::canvas : LyricTheme::muted);
        g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        g.drawText(done ? juce::String::charToString(0x2713) : juce::String(i + 1),
                   juce::roundToInt(centreX) - 11, juce::roundToInt(stepY) - 11,
                   22, 22, juce::Justification::centred, false);

        const int textWidth = juce::jmax(90, juce::roundToInt(spacing) - 18);
        g.setColour(done || active ? LyricTheme::text : LyricTheme::muted);
        g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
        g.drawText(titles[i], juce::roundToInt(centreX) - textWidth / 2,
                   juce::roundToInt(stepY) + 16, textWidth, 18,
                   juce::Justification::centred, false);

        if (!layout.compact)
        {
            g.setColour(LyricTheme::subtle);
            g.setFont(juce::FontOptions(10.5f));
            g.drawText(details[i], juce::roundToInt(centreX) - textWidth / 2,
                       juce::roundToInt(stepY) + 34, textWidth, 16,
                       juce::Justification::centred, false);
        }
    }

    auto statusDivider = layout.workflow.reduced(20, 0);
    statusDivider.setTop(layout.workflow.getBottom() - statusHeight - 4);
    g.setColour(LyricTheme::borderSoft);
    g.drawHorizontalLine(statusDivider.getY(), (float)statusDivider.getX(),
                         (float)statusDivider.getRight());

    auto settingsTitle = layout.settings.reduced(20, 0).removeFromTop(layout.compact ? 43 : 48);
    g.setColour(LyricTheme::text);
    g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
    g.drawText("Export settings", settingsTitle, juce::Justification::centredLeft, false);
    g.setColour(LyricTheme::borderSoft);
    g.drawHorizontalLine(settingsTitle.getBottom(), (float)settingsTitle.getX(),
                         (float)settingsTitle.getRight());

    if (displayedState == VideoExporter::State::error)
    {
        g.setColour(LyricTheme::danger.withAlpha(0.72f));
        g.drawRoundedRectangle(layout.workflow.toFloat().reduced(0.75f), 12.0f, 1.5f);
    }
}

void ExportPanel::resized()
{
    const auto layout = makeExportLayout(getLocalBounds());

    auto header = layout.header;
    titleLabel.setBounds(header.removeFromTop(layout.compact ? 34 : 39));
    subtitleLabel.setBounds(header.removeFromTop(23));

    const int statusHeight = layout.compact ? 30 : 32;
    auto statusRow = layout.workflow.reduced(20, 0).removeFromBottom(statusHeight);
    stateLabel.setBounds(statusRow.removeFromLeft(layout.compact ? 132 : 150));
    statusRow.removeFromLeft(8);
    stateDetailLabel.setBounds(statusRow);
    progressBar.setBounds(layout.workflow.getX() + 1, layout.workflow.getBottom() - 4,
                          layout.workflow.getWidth() - 2, 4);

    auto settings = layout.settings.reduced(layout.compact ? 16 : 20);
    settingsSummary.setBounds(layout.settings.reduced(20, 0)
        .removeFromTop(layout.compact ? 43 : 48).withTrimmedLeft(160));
    settings.removeFromTop(layout.compact ? 35 : 40);

    auto destination = settings.removeFromTop(layout.compact ? 65 : 70);
    outputLabel.setBounds(destination.removeFromTop(20));
    auto destinationControls = destination.removeFromTop(36);
    auto chooseArea = destinationControls.removeFromRight(layout.compact ? 104 : 116);
    destinationControls.removeFromRight(8);
    outputPath.setBounds(destinationControls);
    browseButton.setBounds(chooseArea);

    settings.removeFromTop(layout.compact ? 8 : 12);

    auto placeVerticalField = [](juce::Rectangle<int> area, juce::Label& label,
                                 juce::Component& control)
    {
        label.setBounds(area.removeFromTop(19));
        area.removeFromTop(3);
        control.setBounds(area.removeFromTop(34));
    };

    const bool wide = settings.getWidth() >= 620;
    if (wide)
    {
        const int gap = layout.compact ? 12 : 16;
        auto comboRow = settings.removeFromTop(resolutionBox.getSelectedId() == 5 ? 104 : 58);
        const int columnWidth = (comboRow.getWidth() - gap * 2) / 3;
        auto resolutionArea = comboRow.removeFromLeft(columnWidth);
        comboRow.removeFromLeft(gap);
        auto frameRateArea = comboRow.removeFromLeft(columnWidth);
        comboRow.removeFromLeft(gap);
        auto formatArea = comboRow;

        auto resolutionTop = resolutionArea.removeFromTop(58);
        placeVerticalField(resolutionTop, resolutionLabel, resolutionBox);
        if (resolutionBox.getSelectedId() == 5)
        {
            customResLabel.setBounds(resolutionArea.removeFromTop(16));
            resolutionArea.removeFromTop(2);
            auto customControls = resolutionArea.removeFromTop(28);
            auto widthArea = customControls.removeFromLeft((customControls.getWidth() - 8) / 2);
            customControls.removeFromLeft(8);
            customWidth.setBounds(widthArea);
            customHeight.setBounds(customControls);
        }
        placeVerticalField(frameRateArea, fpsLabel, fpsBox);
        placeVerticalField(formatArea, formatLabel, formatBox);

        settings.removeFromTop(layout.compact ? 8 : 12);
        auto sliderRow = settings.removeFromTop(58);
        auto bitrateArea = sliderRow.removeFromLeft((sliderRow.getWidth() - gap) / 2);
        sliderRow.removeFromLeft(gap);
        placeVerticalField(bitrateArea, bitrateLabel, bitrateSlider);
        placeVerticalField(sliderRow, cpuLabel, cpuSlider);
    }
    else
    {
        const int gap = 10;
        auto takeTwoColumns = [&settings, gap](int height)
        {
            auto row = settings.removeFromTop(height);
            auto left = row.removeFromLeft((row.getWidth() - gap) / 2);
            row.removeFromLeft(gap);
            return std::pair<juce::Rectangle<int>, juce::Rectangle<int>> { left, row };
        };

        auto first = takeTwoColumns(58);
        placeVerticalField(first.first, resolutionLabel, resolutionBox);
        placeVerticalField(first.second, fpsLabel, fpsBox);
        if (resolutionBox.getSelectedId() == 5)
        {
            settings.removeFromTop(6);
            auto customRow = settings.removeFromTop(28);
            customResLabel.setBounds(customRow.removeFromLeft(108));
            auto widthArea = customRow.removeFromLeft((customRow.getWidth() - 8) / 2);
            customRow.removeFromLeft(8);
            customWidth.setBounds(widthArea);
            customHeight.setBounds(customRow);
        }
        settings.removeFromTop(8);
        auto second = takeTwoColumns(58);
        placeVerticalField(second.first, formatLabel, formatBox);
        placeVerticalField(second.second, bitrateLabel, bitrateSlider);
        settings.removeFromTop(8);
        auto cpuArea = settings.removeFromTop(58);
        placeVerticalField(cpuArea, cpuLabel, cpuSlider);

    }

    if (hardwareToggle.isVisible())
    {
        settings.removeFromTop(layout.compact ? 6 : 10);
        auto row = settings.removeFromTop(28);
        hardwareToggle.setBounds(row.removeFromLeft(210));
        row.removeFromLeft(8);
        hardwareStatus.setBounds(row);
    }
    qualityHint.setBounds(settings.removeFromTop(juce::jmin(42, settings.getHeight())).reduced(2, 2));
    updateHint();

    auto footer = layout.footer;
    backButton.setBounds(footer.removeFromLeft(layout.compact ? 126 : 136));

    const int armWidth = layout.compact ? 178 : 198;
    armButton.setBounds(footer.removeFromRight(armWidth));
    if (showInFinderButton.isVisible())
    {
        footer.removeFromRight(8);
        showInFinderButton.setBounds(footer.removeFromRight(layout.compact ? 122 : 136));
        footer.removeFromRight(8);
        playButton.setBounds(footer.removeFromRight(layout.compact ? 104 : 116));
    }
    else
    {
        showInFinderButton.setBounds({});
        playButton.setBounds({});
    }
}

void ExportPanel::updateSettingsSummary()
{
    const auto settings = collectSettings();
    settingsSummary.setText(juce::String(FrameFormats::shortName(frameFormat)) + "  /  " + juce::String(settings.width)
                            + " x " + juce::String(settings.height) + "  /  " + juce::String(settings.fps) + " fps",
                            juce::dontSendNotification);
}

void ExportPanel::armExport()
{
    if (processorPtr == nullptr)
        return;

    auto settings = collectSettings();
    outputPath.setText(settings.outputPath, juce::dontSendNotification);
    outputPath.setTooltip(settings.outputPath);
    completedOutputPath.clear();
    showInFinderButton.setVisible(false);

    if (auto* host = processorPtr->getAppHost())
    {
        // The app renders the whole song straight away.
        juce::String error;
        if (!host->startExport(settings, crtParams, error))
        {
            displayedState = VideoExporter::State::error;
            stateLabel.setText("Cannot export yet", juce::dontSendNotification);
            stateLabel.setColour(juce::Label::textColourId, LyricTheme::danger);
            stateDetailLabel.setText(error, juce::dontSendNotification);
            repaint();
            return;
        }
    }
    else if (!processorPtr->armDawExport(settings, crtParams))
    {
        displayedState = VideoExporter::State::error;
        stateLabel.setText("Could not arm", juce::dontSendNotification);
        stateLabel.setColour(juce::Label::textColourId, LyricTheme::danger);
        stateDetailLabel.setText("Check the destination and try again.", juce::dontSendNotification);
        repaint();
        return;
    }

    updateStateDisplay(processorPtr->getExportProgress());
}

void ExportPanel::chooseDestination()
{
    const auto extension = formatBox.getSelectedId() >= 2 ? ".mov" : ".mp4";
    auto initialPath = outputPath.getText().trim();
    if (initialPath.isEmpty())
        initialPath = createTimestampedOutputPath(extension);

    fileChooser = std::make_unique<juce::FileChooser>(
        "Choose video destination", juce::File(initialPath), "*" + juce::String(extension));

    browseButton.setEnabled(false);
    juce::Component::SafePointer<ExportPanel> safeThis(this);
    fileChooser->launchAsync(juce::FileBrowserComponent::saveMode
                             | juce::FileBrowserComponent::canSelectFiles
                             | juce::FileBrowserComponent::warnAboutOverwriting,
        [safeThis, extension](const juce::FileChooser& chooser)
        {
            if (safeThis == nullptr)
                return;

            safeThis->browseButton.setEnabled(true);
            auto file = chooser.getResult();
            if (file == juce::File{})
                return;

            auto path = file.getFullPathName();
            if (!file.getFileExtension().equalsIgnoreCase(extension))
                path += extension;

            safeThis->completedOutputPath.clear();
            safeThis->showInFinderButton.setVisible(false);
            safeThis->outputPath.setText(path, juce::dontSendNotification);
            safeThis->outputPath.setTooltip(path);
            safeThis->resized();
        });
}

void ExportPanel::showCompletedFile()
{
    if (completedOutputPath.isEmpty())
        return;

    const juce::File output(completedOutputPath);
    if (output.existsAsFile())
        output.revealToUser();
}

void ExportPanel::visibilityChanged()
{
    if (isVisible())
    {
        startTimerHz(10);
        timerCallback();
    }
    else
        stopTimer();
}

void ExportPanel::timerCallback()
{
    if (processorPtr != nullptr)
        updateStateDisplay(processorPtr->getExportProgress());
    if (!hardwareKnown && hardwareToggle.isVisible() && VideoExporter::hardwareProbeFinished())
        updateHardwareStatus();
}

void ExportPanel::updateHardwareStatus()
{
    hardwareKnown = true;
    const auto encoder = VideoExporter::findHardwareEncoder();
    const bool available = encoder.isNotEmpty();
    hardwareToggle.setEnabled(available && !isExportActive());
    hardwareToggle.setToggleState(available, juce::dontSendNotification);
    hardwareStatus.setText(available ? "Encodes with " + VideoExporter::describeEncoder(encoder)
                                     : juce::String("No NVIDIA or AMD video encoder found: the CPU encodes"),
                           juce::dontSendNotification);
}

void ExportPanel::updateStateDisplay(const VideoExporter::ExportProgress& progress)
{
    displayedState = progress.state;
    const bool active = progress.state == VideoExporter::State::armed
                     || progress.state == VideoExporter::State::capturing
                     || progress.state == VideoExporter::State::finalizing;
    setControlsEnabled(!active);

    // In a DAW there is no cancel while the bounce runs (rendering or
    // finishing), only disarming beforehand; the app renders by itself, so
    // it can always be cancelled.
    const bool running = progress.state == VideoExporter::State::capturing
                      || progress.state == VideoExporter::State::finalizing;
    armButton.setVisible(!running || app());
    if (app() && (running || progress.state == VideoExporter::State::armed))
    {
        armButton.setButtonText("Cancel export");
        armButton.setColour(juce::TextButton::buttonColourId, LyricTheme::danger);
        armButton.setColour(juce::TextButton::textColourOffId, LyricTheme::canvas);
    }
    else if (progress.state == VideoExporter::State::armed)
    {
        armButton.setButtonText("Disarm export");
        armButton.setColour(juce::TextButton::buttonColourId, LyricTheme::danger);
        armButton.setColour(juce::TextButton::textColourOffId, LyricTheme::canvas);
    }
    else if (progress.state == VideoExporter::State::complete)
    {
        armButton.setButtonText("Export another");
        armButton.setColour(juce::TextButton::buttonColourId, LyricTheme::raised);
        armButton.setColour(juce::TextButton::textColourOffId, LyricTheme::text);
    }
    else if (!running)
    {
        armButton.setButtonText(app() ? "Export" : "Arm export");
        armButton.setColour(juce::TextButton::buttonColourId, LyricTheme::accent);
        armButton.setColour(juce::TextButton::textColourOffId, LyricTheme::canvas);
    }

    // VST3 does not provide the host's bounce end time. Show honest stage
    // completion instead of a fabricated render percentage or moving marquee.
    switch (progress.state)
    {
        case VideoExporter::State::armed:      progressValue = app() ? 0.0 : 1.0 / 3.0; break;
        case VideoExporter::State::capturing:
            // The app knows the song's length: real progress while rendering.
            progressValue = app() ? juce::jlimit(0.0, 0.92, (double)progress.progress) : 1.0 / 3.0;
            break;
        case VideoExporter::State::finalizing:
            progressValue = 2.0 / 3.0 + juce::jlimit(0.0, 1.0,
                ((double)progress.progress - 0.92) / 0.08) / 3.0;
            break;
        case VideoExporter::State::complete:   progressValue = 1.0; break;
        case VideoExporter::State::idle:       progressValue = 0.0; break;
        case VideoExporter::State::error:      break; // Retain progress reached before failure.
    }
    progressBar.setVisible(progress.state != VideoExporter::State::idle);
    progressBar.setColour(juce::ProgressBar::foregroundColourId,
                          stateColourFor(progress.state));
    progressBar.repaint();

    juce::String stateText = app() ? "Ready" : "Ready to arm";
    juce::String detail = app() ? "Choose settings, then export." : "Choose settings, arm export, then bounce your song in the DAW.";
    stateDetailLabel.setTooltip({});
    switch (progress.state)
    {
        case VideoExporter::State::armed:
            stateText = app() ? "Starting" : "Waiting for DAW";
            detail = app() ? "Starting the render..." : "Armed. Start an offline bounce in your DAW.";
            break;
        case VideoExporter::State::capturing:
            stateText = app() ? "Rendering" : "DAW bounce active";
            detail = progress.statusText.isNotEmpty()
                       ? progress.statusText : "Rendering video from the bounced audio...";
            if (progress.encoder.isNotEmpty()) detail << "  |  " << progress.encoder;
            break;
        case VideoExporter::State::finalizing:
            stateText = "Finishing video";
            detail = progress.statusText.isNotEmpty()
                       ? progress.statusText : "Attaching the bounced audio...";
            break;
        case VideoExporter::State::complete:
            stateText = "Video ready";
            if (progress.outputPath.isNotEmpty())
            {
                completedOutputPath = progress.outputPath;
                detail = "Saved " + juce::File(progress.outputPath).getFileName();
                stateDetailLabel.setTooltip(progress.outputPath);
            }
            else
            {
                detail = "Export completed successfully.";
            }
            break;
        case VideoExporter::State::error:
            stateText = "Export issue";
            detail = progress.hasError && progress.errorText.isNotEmpty()
                       ? progress.errorText : "The export could not be completed.";
            break;
        case VideoExporter::State::idle:
            if (app() && progress.statusText == "Export disarmed")
                detail = "Export cancelled. The unfinished video was deleted.";
            else if (progress.statusText.isNotEmpty() && progress.statusText != "Ready")
                detail = progress.statusText;
            break;
    }

    stateLabel.setText(stateText, juce::dontSendNotification);
    stateLabel.setColour(juce::Label::textColourId, stateColourFor(progress.state));
    stateDetailLabel.setText(detail, juce::dontSendNotification);

    const bool canReveal = progress.state == VideoExporter::State::complete
                        && completedOutputPath.isNotEmpty()
                        && juce::File(completedOutputPath).existsAsFile();
    if (showInFinderButton.isVisible() != canReveal)
    {
        showInFinderButton.setVisible(canReveal);
        playButton.setVisible(canReveal);
        resized();
    }

    repaint();
}

void ExportPanel::setControlsEnabled(bool enabled)
{
    resolutionBox.setEnabled(enabled);
    customWidth.setEnabled(enabled);
    customHeight.setEnabled(enabled);
    fpsBox.setEnabled(enabled);
    bitrateSlider.setEnabled(enabled);
    formatBox.setEnabled(enabled);
    cpuSlider.setEnabled(enabled);
    outputPath.setEnabled(enabled);
    browseButton.setEnabled(enabled);
    hardwareToggle.setEnabled(enabled && hardwareKnown && VideoExporter::findHardwareEncoder().isNotEmpty());
}

VideoExporter::ExportSettings ExportPanel::collectSettings() const
{
    VideoExporter::ExportSettings settings;
    settings.fps = fpsBox.getSelectedId() == 1 ? 24
                 : fpsBox.getSelectedId() == 3 ? 60 : 30;
    settings.bitrate = (int)std::lround(bitrateSlider.getValue() * 1000000.0);

    const auto sizes = FrameFormats::exportSizes(frameFormat);
    const int selected = resolutionBox.getSelectedId();
    if (selected == 5)
    {
        settings.width = juce::jlimit(64, 7680, customWidth.getText().getIntValue());
        settings.height = juce::jlimit(64, 7680, customHeight.getText().getIntValue());
    }
    else
    {
        const auto& size = sizes[(size_t)juce::jlimit(0, (int)sizes.size() - 1, selected - 1)];
        settings.width = size.width;
        settings.height = size.height;
    }

    // YUV420 requires even dimensions.
    settings.width += settings.width & 1;
    settings.height += settings.height & 1;
    settings.outputPath = getOutputPath();
    settings.hardwareEncoding = hardwareToggle.isVisible() && hardwareToggle.getToggleState();
    settings.alpha = formatBox.getSelectedId() == 3 ? VideoExporter::ExportSettings::Alpha::light
                   : formatBox.getSelectedId() == 4 ? VideoExporter::ExportSettings::Alpha::key
                   : VideoExporter::ExportSettings::Alpha::none;

    int cores = (int)std::thread::hardware_concurrency();
    if (cores < 1)
        cores = 4;
    settings.renderThreads = juce::jmax(1, (int)std::lround(cores * cpuSlider.getValue() / 100.0));
    return settings;
}

juce::String ExportPanel::getOutputPath() const
{
    const auto wantedExtension = formatBox.getSelectedId() >= 2 ? ".mov" : ".mp4";
    auto path = outputPath.getText().trim();
    if (path.isEmpty())
        path = createTimestampedOutputPath(wantedExtension);

    auto extension = juce::File(path).getFileExtension();
    if (extension.equalsIgnoreCase(".mp4") || extension.equalsIgnoreCase(".mov"))
        path = path.dropLastCharacters(extension.length());

    auto candidate = juce::File(path + wantedExtension);
    if (candidate.exists())
        candidate = candidate.getNonexistentSibling(true);
    return candidate.getFullPathName();
}

juce::String ExportPanel::createTimestampedOutputPath(const juce::String& extension) const
{
    const auto desktop = juce::File::getSpecialLocation(juce::File::userDesktopDirectory);
    const auto now = juce::Time::getCurrentTime();
    const auto milliseconds = juce::String(now.toMilliseconds() % 1000).paddedLeft('0', 3);
    const auto timestamp = now.formatted("%Y-%m-%d_%H-%M-%S") + "_" + milliseconds;
    auto output = desktop.getChildFile(juce::String(Edition::productName) + "_" + timestamp + extension);
    if (output.exists())
        output = output.getNonexistentSibling(true);
    return output.getFullPathName();
}

void ExportPanel::setFrameFormat(FrameFormat format)
{
    if (format == frameFormat && resolutionBox.getNumItems() > 0) return;
    frameFormat = format;
    const int selected = resolutionBox.getSelectedId();
    resolutionBox.clear(juce::dontSendNotification);
    for (const auto& size : FrameFormats::exportSizes(format))
        resolutionBox.addItem(size.label, resolutionBox.getNumItems() + 1);
    resolutionBox.addItem("Custom", 5);
    resolutionBox.setSelectedId(selected > 0 ? selected : 2, juce::dontSendNotification);
    if (selected == 5)
    {
        // A custom size keeps its area but takes the new shape.
        const auto size = FrameFormats::exportSizes(format)[1];
        customWidth.setText(juce::String(size.width), false);
        customHeight.setText(juce::String(size.height), false);
    }
    resolutionBox.setTooltip(juce::String("Video size for ") + FrameFormats::description(format)
                             + ". Change the frame from the preview's frame menu.");
    updateSettingsSummary();
    resized();
    repaint();
}

void ExportPanel::setChecklist(std::vector<ChecklistItem> items)
{
    if (items == checklist) return;
    checklist = std::move(items);
    updateHint();
    repaint();
}

void ExportPanel::updateHint()
{
    // Without room beside the settings, the warnings take the hint line.
    juce::StringArray warnings;
    for (const auto& item : checklist)
        if (item.level == ChecklistItem::Level::warning) warnings.add(item.text);
    qualityHint.setDefaultText(makeExportLayout(getLocalBounds()).checklist.isEmpty() && !warnings.isEmpty()
                                   ? (app() ? "Before you export: " : "Before you bounce: ") + warnings.joinIntoString(". ")
                                   : "Higher resolution and frame rate take longer to render. Preview quality does not affect export.");
}
