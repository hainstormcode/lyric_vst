#include "AppEngine.h"
#include "PluginProcessor.h"
#include "Edition.h"

AppEngine::AppEngine(LyricVSTAudioProcessor& p)
    : processor(p), thumbnail(512, formats, thumbnailCache)
{
    formats.registerBasicFormats();
    readAheadThread.startThread(juce::Thread::Priority::normal);
    thumbnail.addChangeListener(this);
    processor.setPlayHead(&playHead);
    processor.setAppHost(this);
}

AppEngine::~AppEngine()
{
    cancelExport();
    thumbnail.removeChangeListener(this);
    transport.setSource(nullptr);
    readerSource.reset();
    processor.setAppHost(nullptr);
    processor.setPlayHead(nullptr);
    readAheadThread.stopThread(2000);
}

// --- The audio track -------------------------------------------------------------

bool AppEngine::canLoadAudioFile(const juce::String& path) const
{
    const juce::File file(path);
    return file.existsAsFile() && const_cast<juce::AudioFormatManager&>(formats).findFormatForFileExtension(file.getFileExtension()) != nullptr;
}

bool AppEngine::loadAudioFile(const juce::File& file)
{
    if (exporting.load())
    {
        showError("Export in progress", "The song can be changed when the export has finished.");
        return false;
    }
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (reader == nullptr || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0)
    {
        showError("Could not open the audio file",
                  file.getFileName() + " is not an audio file " + Edition::productName + " can read.\n\nSupported: "
                      + formats.getWildcardForAllFormats().replace("*", "").replace(";", ", "));
        return false;
    }

    transport.stop();
    const double sampleRate = reader->sampleRate;
    const double length = (double)reader->lengthInSamples / sampleRate;
    auto source = std::make_unique<juce::AudioFormatReaderSource>(reader.release(), true);
    transport.setSource(source.get(), 32768, &readAheadThread, sampleRate, 2);
    readerSource = std::move(source); // After the transport lets go of the previous one.
    audioFile = file;
    audioLength.store(length);
    thumbnail.setSource(new juce::FileInputSource(file));
    transport.setPosition(0.0);
    playheadSeconds.store(0.0);
    ++audioVersion;
    if (onSessionChanged) onSessionChanged();
    return true;
}

bool AppEngine::isProjectFile(const juce::String& path) const
{
    return juce::File(path).hasFileExtension(Edition::audioLab ? "audiolab" : "lyricvst");
}

void AppEngine::chooseAudioFile()
{
    const auto start = audioFile.existsAsFile() ? audioFile.getParentDirectory()
                                                : juce::File::getSpecialLocation(juce::File::userMusicDirectory);
    chooser = std::make_unique<juce::FileChooser>("Choose the song", start, formats.getWildcardForAllFormats());
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                         [this](const juce::FileChooser& fc)
                         {
                             if (const auto file = fc.getResult(); file.existsAsFile()) loadAudioFile(file);
                         });
}

void AppEngine::removeAudio()
{
    if (exporting.load() || !hasAudio()) return;
    transport.stop();
    transport.setSource(nullptr);
    readerSource.reset();
    thumbnail.clear();
    audioFile = juce::File();
    audioLength.store(0.0);
    playheadSeconds.store(0.0);
    ++audioVersion;
    if (onSessionChanged) onSessionChanged();
}

void AppEngine::changeListenerCallback(juce::ChangeBroadcaster*)
{
    ++audioVersion; // The waveform has more detail.
}

void AppEngine::showError(const juce::String& title, const juce::String& message)
{
    if (onError) onError(title, message);
    else juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, title, message);
}

// --- The transport ---------------------------------------------------------------

bool AppEngine::isPlaying() const
{
    return !exporting.load() && transport.isPlaying();
}

void AppEngine::setPlaying(bool playing)
{
    if (exporting.load()) return;
    if (!playing) { transport.stop(); return; }
    if (!hasAudio()) return;
    if (transport.getCurrentPosition() >= audioLength.load() - 0.05) transport.setPosition(0.0);
    transport.start();
}

double AppEngine::getPlayPosition() const
{
    return playheadSeconds.load();
}

void AppEngine::setPlayPosition(double seconds)
{
    if (exporting.load()) return;
    seconds = juce::jlimit(0.0, juce::jmax(0.0, audioLength.load()), seconds);
    transport.setPosition(seconds);
    playheadSeconds.store(seconds); // Seen at once, also without an audio device.
}

void AppEngine::setTempo(double bpm)
{
    bpm = bpm > 0.0 ? juce::jlimit(20.0, 400.0, bpm) : 0.0;
    if (std::abs(bpm - tempo.load()) < 1.0e-6) return;
    tempo.store(bpm);
    if (onSessionChanged) onSessionChanged();
}

juce::Optional<juce::AudioPlayHead::PositionInfo> AppEngine::PlayHead::getPosition() const
{
    PositionInfo info;
    const double seconds = engine.playheadSeconds.load();
    info.setTimeInSeconds(seconds);
    info.setIsPlaying(engine.playheadPlaying.load());
    if (const double bpm = engine.tempo.load(); bpm > 0.0)
    {
        const double ppq = seconds * bpm / 60.0;
        info.setBpm(bpm);
        info.setPpqPosition(ppq);
        info.setTimeSignature(TimeSignature { 4, 4 });
        info.setPpqPositionOfLastBarStart(std::floor(ppq / 4.0) * 4.0);
    }
    return info;
}

// --- Playback through the plug-in --------------------------------------------------

void AppEngine::audioDeviceAboutToStart(juce::AudioIODevice* device)
{
    prepare(device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples());
}

void AppEngine::audioDeviceStopped()
{
    release();
}

void AppEngine::prepareProcessor(double sampleRate, int blockSize)
{
    const juce::ScopedLock lock(processor.getCallbackLock());
    processor.setRateAndBufferSizeDetails(sampleRate, blockSize);
    processor.prepareToPlay(sampleRate, blockSize);
}

void AppEngine::prepare(double sampleRate, int blockSize)
{
    deviceRate = sampleRate;
    deviceBlock = blockSize;
    transport.prepareToPlay(blockSize, sampleRate);
    buffer.setSize(2, juce::jmax(blockSize, 4096));
    // An export in progress keeps the plug-in at the song's rate; it moves
    // back to the device's when the export finishes.
    if (!exporting.load()) prepareProcessor(sampleRate, blockSize);
    prepared.store(true);
}

void AppEngine::release()
{
    prepared.store(false);
    transport.releaseResources();
    if (!exporting.load())
    {
        const juce::ScopedLock lock(processor.getCallbackLock());
        processor.releaseResources();
    }
}

void AppEngine::audioDeviceIOCallbackWithContext(const float* const*, int, float* const* outputs, int numOutputs,
                                                 int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    renderBlock(outputs, numOutputs, numSamples);
}

void AppEngine::renderBlock(float* const* outputs, int numOutputs, int numSamples)
{
    const auto silence = [&]
    {
        for (int channel = 0; channel < numOutputs; ++channel)
            if (outputs[channel] != nullptr) juce::FloatVectorOperations::clear(outputs[channel], numSamples);
    };
    // During an export the worker drives the plug-in; the speakers stay quiet.
    if (!prepared.load() || exporting.load())
    {
        silence();
        return;
    }
    if (numSamples > buffer.getNumSamples())
        buffer.setSize(2, numSamples, false, false, true); // Only if the device grows its blocks.

    juce::AudioBuffer<float> block(buffer.getArrayOfWritePointers(), 2, numSamples);
    const bool playing = transport.isPlaying();
    playheadSeconds.store(transport.getCurrentPosition());
    playheadPlaying.store(playing);
    transport.getNextAudioBlock(juce::AudioSourceChannelInfo(block));
    midi.clear();
    {
        const juce::ScopedLock lock(processor.getCallbackLock());
        if (processor.isSuspended()) block.clear();
        else processor.processBlock(block, midi);
    }
    for (int channel = 0; channel < numOutputs; ++channel)
        if (outputs[channel] != nullptr)
            juce::FloatVectorOperations::copy(outputs[channel], block.getReadPointer(juce::jmin(channel, 1)), numSamples);
}

// --- Export: the whole song through the plug-in, offline --------------------------

bool AppEngine::startExport(const VideoExporter::ExportSettings& settings, const LookParams& look, juce::String& error)
{
    if (exporting.load() || processor.isExporting())
    {
        error = "An export is already running.";
        return false;
    }
    if (exportThread.joinable()) exportThread.join();
    if (!hasAudio())
    {
        error = "Add a song first: drop an audio file on the timeline's audio track, or click it to choose one.";
        return false;
    }
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(audioFile));
    if (reader == nullptr)
    {
        error = "Could not read " + audioFile.getFileName() + ". Is it still there?";
        return false;
    }

    transport.stop();
    exporting.store(true); // From here the audio device leaves the plug-in alone.
    {
        const juce::ScopedLock lock(processor.getCallbackLock());
        processor.setNonRealtime(true);
    }
    prepareProcessor(reader->sampleRate, exportBlockSize);

    auto appSettings = settings;
    appSettings.fromApp = true;
    appSettings.expectedSeconds = audioLength.load();
    if (!processor.armDawExport(appSettings, look))
    {
        {
            const juce::ScopedLock lock(processor.getCallbackLock());
            processor.setNonRealtime(false);
        }
        if (deviceRate > 0.0) prepareProcessor(deviceRate, deviceBlock);
        exporting.store(false);
        error = "Could not start the export. Check that the destination folder can be written to.";
        return false;
    }
    stopExport.store(false);
    exportThread = std::thread([this, source = std::move(reader)]() mutable { runExport(std::move(source)); });
    return true;
}

void AppEngine::runExport(std::unique_ptr<juce::AudioFormatReader> reader)
{
    juce::AudioBuffer<float> block(2, exportBlockSize);
    juce::MidiBuffer noMidi;
    const auto total = reader->lengthInSamples;
    const double rate = reader->sampleRate;
    for (juce::int64 position = 0; position < total && !stopExport.load(); position += exportBlockSize)
    {
        const int count = (int)std::min<juce::int64>(exportBlockSize, total - position);
        block.setSize(2, count, false, false, true);
        reader->read(&block, 0, count, position, true, true); // Mono songs fill both channels.
        playheadSeconds.store((double)position / rate);
        playheadPlaying.store(true);
        {
            // The exporter's bounded queue paces this loop to the renderer.
            const juce::ScopedLock lock(processor.getCallbackLock());
            processor.processBlock(block, noMidi);
        }
        if (!processor.isExporting()) break; // Failed or cancelled.
    }
    processor.getExporter().finishInput();
    while (processor.isExporting())
        juce::Thread::sleep(15);

    {
        const juce::ScopedLock lock(processor.getCallbackLock());
        processor.setNonRealtime(false);
    }
    if (deviceRate > 0.0) prepareProcessor(deviceRate, deviceBlock);
    playheadSeconds.store(transport.getCurrentPosition());
    playheadPlaying.store(false);
    exporting.store(false);
}

void AppEngine::cancelExport()
{
    if (exporting.load())
    {
        stopExport.store(true);
        processor.requestExportCancel();
    }
    waitForExport();
}

void AppEngine::waitForExport()
{
    if (exportThread.joinable()) exportThread.join();
}

// --- Saved with the project --------------------------------------------------------

juce::ValueTree AppEngine::makeSessionState(const juce::File& song, double tempo, double position,
                                            const juce::File& projectFile)
{
    juce::ValueTree state("Session");
    if (song != juce::File())
    {
        state.setProperty("audio", song.getFullPathName(), nullptr);
        if (projectFile != juce::File())
            state.setProperty("audioRelative", song.getRelativePathFrom(projectFile.getParentDirectory()), nullptr);
    }
    state.setProperty("tempo", tempo, nullptr);
    state.setProperty("position", position, nullptr);
    return state;
}

juce::ValueTree AppEngine::getSessionState(const juce::File& projectFile) const
{
    return makeSessionState(hasAudio() ? audioFile : juce::File(), tempo.load(), playheadSeconds.load(), projectFile);
}

juce::File AppEngine::findSong(const juce::ValueTree& state, const juce::File& projectFile)
{
    const juce::String absolute = state.getProperty("audio").toString();
    const juce::String relative = state.getProperty("audioRelative").toString();
    juce::File song;
    if (relative.isNotEmpty() && projectFile != juce::File())
        song = projectFile.getParentDirectory().getChildFile(relative);
    if (!song.existsAsFile() && juce::File::isAbsolutePath(absolute))
        song = juce::File(absolute);
    return song;
}

juce::File AppEngine::setSessionState(const juce::ValueTree& state, const juce::File& projectFile)
{
    tempo.store(juce::jmax(0.0, (double)state.getProperty("tempo", 0.0)));
    if (state.getProperty("audio").toString().isEmpty() && state.getProperty("audioRelative").toString().isEmpty())
    {
        removeAudio();
        return {};
    }
    const auto song = findSong(state, projectFile);
    if (!song.existsAsFile()) return song;
    if (!loadAudioFile(song)) return {};
    setPlayPosition((double)state.getProperty("position", 0.0));
    return {};
}
