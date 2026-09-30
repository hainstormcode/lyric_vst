// Reads the sound After Effects plays for this effect's composition (every
// audio layer, mixed: the audio in the timeline) through the AEGP sound-data
// suites, for the "Analyze Comp Audio" button.
//
// This is the one part of the plug-in that depends on AEGP suite versions and
// signatures, which change between SDK releases. If it does not compile
// against your SDK, adjust the suite accessors / the AEGP_RenderNewItemSoundData
// call here (see the sound-data section of the SDK guide); nothing else in the
// plug-in depends on it.
#include "LyricVstAE.h"

bool bakeCompAudio(PF_InData* in_data, std::vector<float>& interleaved, double& sampleRate,
                   double& layerOffsetSeconds, std::string& error)
{
    interleaved.clear();
    sampleRate = 44100.0;
    layerOffsetSeconds = 0.0;
    try
    {
        AEGP_SuiteHandler suites(in_data->pica_basicP);

        AEGP_LayerH layer = nullptr;
        if (suites.PFInterfaceSuite1()->AEGP_GetEffectLayer(in_data->effect_ref, &layer) != A_Err_NONE || layer == nullptr)
        {
            error = "Could not find this effect's layer.";
            return false;
        }
        AEGP_CompH comp = nullptr;
        suites.LayerSuite9()->AEGP_GetLayerParentComp(layer, &comp);
        AEGP_ItemH item = nullptr;
        suites.CompSuite11()->AEGP_GetItemFromComp(comp, &item);

        A_Time duration = { 0, 1 }, offset = { 0, 1 };
        suites.ItemSuite9()->AEGP_GetItemDuration(item, &duration);
        suites.LayerSuite9()->AEGP_GetLayerOffset(layer, &offset);
        layerOffsetSeconds = offset.scale != 0 ? (double)offset.value / (double)offset.scale : 0.0;

        const double totalSeconds = duration.scale != 0 ? (double)duration.value / (double)duration.scale : 0.0;
        if (totalSeconds <= 0.0)
        {
            error = "The composition has no duration.";
            return false;
        }

        // In 30-second pieces, so a long comp never needs one huge request.
        const double chunkSeconds = 30.0;
        for (double start = 0.0; start < totalSeconds; start += chunkSeconds)
        {
            const double length = (totalSeconds - start < chunkSeconds) ? totalSeconds - start : chunkSeconds;
            A_Time startTime = { (A_long)(start * 1000.0 + 0.5), 1000 };
            A_Time lengthTime = { (A_long)(length * 1000.0 + 0.5), 1000 };

            AEGP_SoundDataH sound = nullptr;
            const A_Err renderErr = suites.RenderSuite4()->AEGP_RenderNewItemSoundData(
                item, &startTime, &lengthTime, sampleRate, AEGP_SoundEncoding_FLOAT, 4 /*bytes per sample*/, 2 /*channels*/, &sound);
            if (renderErr != A_Err_NONE || sound == nullptr)
            {
                error = "After Effects could not render the composition's audio.";
                return false;
            }
            A_long samples = 0;
            suites.SoundDataSuite1()->AEGP_GetNumSamples(sound, &samples);
            void* data = nullptr;
            suites.SoundDataSuite1()->AEGP_LockSoundDataSamples(sound, &data);
            if (data != nullptr && samples > 0)
            {
                const float* in = static_cast<const float*>(data);
                interleaved.insert(interleaved.end(), in, in + (size_t)samples * 2);
            }
            suites.SoundDataSuite1()->AEGP_UnlockSoundDataSamples(sound);
            suites.SoundDataSuite1()->AEGP_DisposeSoundData(sound);
        }
        if (interleaved.empty())
        {
            error = "The composition has no audio.";
            return false;
        }
        return true;
    }
    catch (...)
    {
        error = "After Effects refused the audio request.";
        return false;
    }
}
