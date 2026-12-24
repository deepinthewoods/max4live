#pragma once
#include <juce_core/juce_core.h>
#include "SamplerBuffer.h"
#include "PitchShiftVoices.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>

namespace vocal {

enum class AbletonTarget {
    Simpler,
    Sampler,
    Granulator
};

struct ExportRequest {
    AbletonTarget target = AbletonTarget::Simpler;
    std::shared_ptr<const FrozenBuffer> buf;
    PlayMode playMode = PlayMode::Chromatic;
    int64_t startSample = 0;
    int64_t lengthSamples = 44100 * 4;
    int rootMidi = 60;
    float fineCents = 0.0f;       // total cent adjustment (Snap Pitch + Fine Tune)
    int octaveShift = 0;
    bool snapPitch = true;
    bool loopOn = false;
    float attackMs = 8.0f;
    float releaseMs = 120.0f;
    float grainSizeMs = 80.0f;
    float grainDensity = 3.0f;
};

struct ExportResult {
    bool ok = false;
    bool loadedInAbleton = false;
    juce::File wavFile;
    juce::File advFile;
    juce::String message;
};

class AbletonExporter
{
public:
    static juce::File getUserLibraryDir()
    {
        auto docs = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
        return docs.getChildFile ("Ableton").getChildFile ("User Library");
    }

    static juce::File getSamplesExportDir()
    {
        auto d = getUserLibraryDir().getChildFile ("Samples").getChildFile ("TN Vocal Sampler");
        d.createDirectory();
        return d;
    }

    static juce::File getPresetsExportDir()
    {
        auto d = getUserLibraryDir().getChildFile ("Presets").getChildFile ("Instruments").getChildFile ("TN Vocal Sampler");
        d.createDirectory();
        return d;
    }

    // Writes 24-bit PCM stereo WAV + standard RIFF 'smpl' chunk (MIDIUnityNote + MIDIPitchFraction)
    static bool writeWavWithSmplChunk (const juce::File& outFile,
                                       const FrozenBuffer& fb,
                                       int rootMidi, float fineCents)
    {
        if (! fb.valid || fb.numSamples <= 0) return false;

        const uint32_t sr = (uint32_t) std::lround ((fb.sampleRate > 8000.0) ? fb.sampleRate : 44100.0);
        const uint16_t numCh = 2;
        const uint16_t bitsPerSample = 24;
        const uint16_t blockAlign = numCh * (bitsPerSample / 8);
        const uint32_t byteRate = sr * blockAlign;
        const uint32_t nSamp = (uint32_t) fb.numSamples;
        const uint32_t dataBytes = nSamp * blockAlign;
        const uint32_t smplChunkDataBytes = 36; // standard RIFF smpl header (0 loops)
        const uint32_t riffSize = 4 + (8 + 16) + (8 + smplChunkDataBytes) + (8 + dataBytes);

        juce::FileOutputStream fos (outFile);
        if (! fos.openedOk()) return false;
        fos.setPosition (0);
        fos.truncate();

        // RIFF header
        fos.write ("RIFF", 4);
        fos.writeInt ((int) riffSize);
        fos.write ("WAVE", 4);

        // fmt chunk
        fos.write ("fmt ", 4);
        fos.writeInt (16);
        fos.writeShort (1); // PCM
        fos.writeShort ((short) numCh);
        fos.writeInt ((int) sr);
        fos.writeInt ((int) byteRate);
        fos.writeShort ((short) blockAlign);
        fos.writeShort ((short) bitsPerSample);

        // smpl chunk (exact root note & fine cent pitch fraction so ANY DAW/sampler reads tuning!)
        // If fineCents < 0, shift unity note down 1 and set positive pitch fraction in [0..100) cents
        int unityNote = std::clamp (rootMidi, 0, 127);
        double fracCents = (double) fineCents;
        if (fracCents < 0.0 && unityNote > 0) { unityNote--; fracCents += 100.0; }
        fracCents = std::clamp (fracCents, 0.0, 99.999);
        const uint32_t pitchFraction = (uint32_t) std::llround ((fracCents / 100.0) * 4294967296.0);

        fos.write ("smpl", 4);
        fos.writeInt ((int) smplChunkDataBytes);
        fos.writeInt (0); // manufacturer
        fos.writeInt (0); // product
        fos.writeInt ((int) std::llround (1e9 / (double) sr)); // sample period ns
        fos.writeInt (unityNote);
        fos.writeInt ((int) pitchFraction);
        fos.writeInt (0); // SMPTE format
        fos.writeInt (0); // SMPTE offset
        fos.writeInt (0); // num sample loops
        fos.writeInt (0); // sampler data

        // data chunk (24-bit signed little-endian stereo)
        fos.write ("data", 4);
        fos.writeInt ((int) dataBytes);

        std::vector<uint8_t> chunkBuf;
        chunkBuf.resize (4096 * blockAlign);
        size_t pos = 0;
        while (pos < nSamp)
        {
            const size_t n = std::min<size_t> (4096, nSamp - pos);
            uint8_t* dst = chunkBuf.data();
            for (size_t i = 0; i < n; ++i)
            {
                const float l = std::clamp (fb.left[pos + i], -1.0f, 1.0f);
                const float r = std::clamp (fb.right[pos + i], -1.0f, 1.0f);
                const int32_t il = (int32_t) std::clamp (std::llround ((double) l * 8388607.0), -8388608LL, 8388607LL);
                const int32_t ir = (int32_t) std::clamp (std::llround ((double) r * 8388607.0), -8388608LL, 8388607LL);
                dst[0] = (uint8_t) (il & 0xFF);
                dst[1] = (uint8_t) ((il >> 8) & 0xFF);
                dst[2] = (uint8_t) ((il >> 16) & 0xFF);
                dst[3] = (uint8_t) (ir & 0xFF);
                dst[4] = (uint8_t) ((ir >> 8) & 0xFF);
                dst[5] = (uint8_t) ((ir >> 16) & 0xFF);
                dst += 6;
            }
            fos.write (chunkBuf.data(), n * blockAlign);
            pos += n;
        }
        fos.flush();
        return true;
    }

    static ExportResult exportPreset (const ExportRequest& req, bool tryAutoLoadInAbleton)
    {
        ExportResult res;
        if (! req.buf || ! req.buf->valid || req.buf->numSamples <= 64)
        {
            res.message = "Freeze audio first before exporting!";
            return res;
        }

        const juce::String targetTag = (req.target == AbletonTarget::Simpler)
                                           ? "Simpler"
                                           : (req.target == AbletonTarget::Sampler ? "Sampler" : "Granulator");
        const juce::String modeTag = (req.playMode == PlayMode::SliceGaps && req.target != AbletonTarget::Granulator)
                                         ? "Slices"
                                         : midiNoteName (req.rootMidi).replace ("#", "s");
        const juce::String stamp = juce::Time::getCurrentTime().formatted ("%H%M%S");
        const juce::String baseName = "TN_Vocal_" + targetTag + "_" + modeTag + "_" + stamp;

        res.wavFile = getSamplesExportDir().getChildFile (baseName + ".wav");
        res.advFile = getPresetsExportDir().getChildFile (baseName + ".adv");

        // 1. Write 24-bit WAV with RIFF smpl root-key metadata
        if (! writeWavWithSmplChunk (res.wavFile, *req.buf, req.rootMidi, req.fineCents))
        {
            res.message = "Failed writing WAV: " + res.wavFile.getFileName();
            return res;
        }

        // 2. Build Ableton .adv preset XML & gzip it
        juce::String advErr;
        bool advOk = false;
        if (req.target == AbletonTarget::Simpler)
            advOk = buildSimplerOrSamplerAdv (req, res.wavFile, res.advFile, false, advErr);
        else if (req.target == AbletonTarget::Sampler)
            advOk = buildSimplerOrSamplerAdv (req, res.wavFile, res.advFile, true, advErr);
        else
            advOk = buildGranulatorAdv (req, res.wavFile, res.advFile, advErr);

        if (! advOk)
        {
            res.message = advErr;
            return res;
        }

        res.ok = true;

        // 3. Optional 1-click automatic load onto a brand-new MIDI track in Ableton Live via AbletonMCP (127.0.0.1:9877)
        if (tryAutoLoadInAbleton)
        {
            const juce::String trackTitle = "Vocal " + targetTag + " "
                                          + (req.playMode == PlayMode::SliceGaps && req.target != AbletonTarget::Granulator
                                                 ? "Slices"
                                                 : midiNoteName (req.rootMidi));
            juce::String loadErr;
            if (autoLoadInAbletonViaTcp (res.advFile.getFileName(), trackTitle, loadErr))
            {
                res.loadedInAbleton = true;
                res.message = "Created '" + trackTitle + "' in Ableton Live!";
                return res;
            }
        }

        res.message = "Saved " + res.advFile.getFileName() + " to User Library (or drag button into Live)";
        return res;
    }

private:
    static juce::File findAbletonCoreLibraryDir()
    {
        juce::File progData ("C:\\ProgramData\\Ableton");
        if (progData.isDirectory())
        {
            auto dirs = progData.findChildFiles (juce::File::findDirectories, false, "*Live 12*");
            // Prefer Live 12 Beta or Live 12 Suite
            for (const auto& d : dirs)
            {
                auto core = d.getChildFile ("Resources").getChildFile ("Core Library");
                if (core.isDirectory())
                    return core;
            }
            // Fallback to any Live version
            auto allDirs = progData.findChildFiles (juce::File::findDirectories, false, "*Live*");
            for (const auto& d : allDirs)
            {
                auto core = d.getChildFile ("Resources").getChildFile ("Core Library");
                if (core.isDirectory())
                    return core;
            }
        }
        return {};
    }

    static juce::File findGranulatorTemplate()
    {
        auto docs = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
        auto packs = docs.getChildFile ("Ableton").getChildFile ("Factory Packs");
        auto g3 = packs.getChildFile ("Granulator III").getChildFile ("Device Templates").getChildFile ("Vanilla Cloud.adv");
        if (g3.existsAsFile()) return g3;
        auto g3Dir = packs.getChildFile ("Granulator III").getChildFile ("Device Templates");
        if (g3Dir.isDirectory())
        {
            auto hits = g3Dir.findChildFiles (juce::File::findFiles, false, "*.adv");
            if (! hits.isEmpty()) return hits[0];
        }
        auto g2 = packs.getChildFile ("M4L Granulator II").getChildFile ("Granulator II").getChildFile ("Presets").getChildFile ("Granulator.adv");
        if (g2.existsAsFile()) return g2;
        return {};
    }

    static std::unique_ptr<juce::XmlElement> loadGzipXml (const juce::File& file)
    {
        juce::FileInputStream fis (file);
        if (! fis.openedOk()) return nullptr;
        juce::GZIPDecompressorInputStream gz (&fis, false, juce::GZIPDecompressorInputStream::gzipFormat);
        const auto xmlStr = gz.readEntireStreamAsString();
        if (xmlStr.isEmpty()) return nullptr;
        return juce::XmlDocument::parse (xmlStr);
    }

    static bool saveGzipXml (const juce::XmlElement& xml, const juce::File& outFile)
    {
        juce::FileOutputStream fos (outFile);
        if (! fos.openedOk()) return false;
        fos.setPosition (0);
        fos.truncate();
        juce::GZIPCompressorOutputStream gz (fos, 6, juce::GZIPCompressorOutputStream::windowBitsGZIP);
        const auto text = xml.toString (juce::XmlElement::TextFormat().withoutHeader());
        const juce::String full = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n" + text;
        gz.write (full.toRawUTF8(), full.getNumBytesAsUTF8());
        gz.flush();
        return true;
    }

    static juce::XmlElement* findDescendantByTag (juce::XmlElement* el, const juce::String& tag)
    {
        if (el == nullptr) return nullptr;
        if (el->hasTagName (tag)) return el;
        for (auto* ch : el->getChildIterator())
            if (auto* found = findDescendantByTag (ch, tag))
                return found;
        return nullptr;
    }

    static void setChildValue (juce::XmlElement* parent, const juce::String& childTag, const juce::String& val)
    {
        if (parent == nullptr) return;
        if (auto* ch = parent->getChildByName (childTag))
            ch->setAttribute ("Value", val);
        else
        {
            auto* n = parent->createNewChildElement (childTag);
            n->setAttribute ("Value", val);
        }
    }

    static void setManualParam (juce::XmlElement* root, const juce::String& paramTag, double val)
    {
        if (auto* p = findDescendantByTag (root, paramTag))
            setChildValue (p, "Manual", juce::String (val, 4));
    }

    static std::unique_ptr<juce::XmlElement> makeMultiSamplePartXml (
        int id, const juce::String& name,
        int keyMin, int keyMax, int rootKey, int detuneCents,
        int64_t sampleStart, int64_t sampleEnd, int64_t totalSamples, double sampleRate,
        bool loopOn, const juce::File& wavFile, const juce::String& relPath,
        const std::vector<double>& manualSliceSecs)
    {
        auto msp = std::make_unique<juce::XmlElement> ("MultiSamplePart");
        msp->setAttribute ("Id", id);
        msp->setAttribute ("InitUpdateAreSlicesFromOnsetsEditableAfterRead", "false");
        msp->setAttribute ("HasImportedSlicePoints", manualSliceSecs.empty() ? "false" : "true");
        msp->setAttribute ("NeedsAnalysisData", "false");

        setChildValue (msp.get(), "LomId", "0");
        setChildValue (msp.get(), "Name", name);
        setChildValue (msp.get(), "Selection", id == 0 ? "true" : "false");
        setChildValue (msp.get(), "IsActive", "true");
        setChildValue (msp.get(), "Solo", "false");

        auto addRange = [&] (const char* tag, int mn, int mx) {
            auto* r = msp->createNewChildElement (tag);
            setChildValue (r, "Min", juce::String (mn));
            setChildValue (r, "Max", juce::String (mx));
            setChildValue (r, "CrossfadeMin", juce::String (mn));
            setChildValue (r, "CrossfadeMax", juce::String (mx));
        };
        addRange ("KeyRange", keyMin, keyMax);
        addRange ("VelocityRange", 1, 127);
        addRange ("SelectorRange", 0, 127);

        setChildValue (msp.get(), "RootKey", juce::String (std::clamp (rootKey, 0, 127)));
        setChildValue (msp.get(), "Detune", juce::String (std::clamp (detuneCents, -50, 50)));
        setChildValue (msp.get(), "TuneScale", "100");
        setChildValue (msp.get(), "Panorama", "0");
        setChildValue (msp.get(), "Volume", "1");
        setChildValue (msp.get(), "Link", "false");

        const int64_t sStart = std::clamp<int64_t> (sampleStart, 0, std::max<int64_t> (0, totalSamples - 2));
        const int64_t sEnd   = std::clamp<int64_t> (sampleEnd, sStart + 1, std::max<int64_t> (1, totalSamples - 1));
        setChildValue (msp.get(), "SampleStart", juce::String (sStart));
        setChildValue (msp.get(), "SampleEnd", juce::String (sEnd));

        auto* sLoop = msp->createNewChildElement ("SustainLoop");
        setChildValue (sLoop, "Start", juce::String (sStart));
        setChildValue (sLoop, "End", juce::String (sEnd));
        setChildValue (sLoop, "Mode", loopOn ? "1" : "0");
        setChildValue (sLoop, "Crossfade", loopOn ? "512" : "0");
        setChildValue (sLoop, "Detune", "0");

        auto* rLoop = msp->createNewChildElement ("ReleaseLoop");
        setChildValue (rLoop, "Start", juce::String (sStart));
        setChildValue (rLoop, "End", juce::String (sEnd));
        setChildValue (rLoop, "Mode", "3");
        setChildValue (rLoop, "Crossfade", "0");
        setChildValue (rLoop, "Detune", "0");

        // SampleRef pointing directly to the exported User Library WAV
        auto* sRef = msp->createNewChildElement ("SampleRef");
        auto* fRef = sRef->createNewChildElement ("FileRef");
        const juce::String fwdPath = wavFile.getFullPathName().replace ("\\", "/");
        setChildValue (fRef, "RelativePathType", "6"); // 6 = User Library relative + absolute Path fallback
        setChildValue (fRef, "RelativePath", relPath);
        setChildValue (fRef, "Path", fwdPath);
        setChildValue (fRef, "Type", "1");
        setChildValue (fRef, "LivePackName", "");
        setChildValue (fRef, "LivePackId", "");
        setChildValue (fRef, "OriginalFileSize", juce::String (wavFile.getSize()));
        setChildValue (fRef, "OriginalCrc", "0");

        setChildValue (sRef, "LastModDate", juce::String (wavFile.getLastModificationTime().toMilliseconds() / 1000));
        sRef->createNewChildElement ("SourceContext");
        setChildValue (sRef, "SampleUsageHint", "0");
        setChildValue (sRef, "DefaultDuration", juce::String (totalSamples));
        setChildValue (sRef, "DefaultSampleRate", juce::String ((int) std::lround (sampleRate)));
        setChildValue (sRef, "SamplesToAutoWarp", "0");

        setChildValue (msp.get(), "SlicingThreshold", "100");
        setChildValue (msp.get(), "SlicingBeatGrid", "4");
        setChildValue (msp.get(), "SlicingRegions", "8");
        setChildValue (msp.get(), "SlicingStyle", manualSliceSecs.empty() ? "0" : "3"); // 3 = Manual slices

        msp->createNewChildElement ("InitialSlicePointsFromOnsets");
        msp->createNewChildElement ("SlicePoints");
        auto* manSlices = msp->createNewChildElement ("ManualSlicePoints");
        for (double sec : manualSliceSecs)
        {
            auto* sp = manSlices->createNewChildElement ("SlicePoint");
            sp->setAttribute ("TimeInSeconds", juce::String (sec, 6));
            sp->setAttribute ("Rank", "0");
            sp->setAttribute ("NormalizedEnergy", "1");
        }
        msp->createNewChildElement ("BeatSlicePoints");
        msp->createNewChildElement ("RegionSlicePoints");
        setChildValue (msp.get(), "UseDynamicBeatSlices", "true");
        setChildValue (msp.get(), "UseDynamicRegionSlices", "true");
        setChildValue (msp.get(), "AreSlicesFromOnsetsEditable", "true");

        return msp;
    }

    static bool buildSimplerOrSamplerAdv (const ExportRequest& req, const juce::File& wavFile,
                                          const juce::File& advFile, bool isSampler, juce::String& errOut)
    {
        auto coreDir = findAbletonCoreLibraryDir();
        auto tpl = coreDir.getChildFile ("Defaults").getChildFile ("Instruments")
                          .getChildFile (isSampler ? "Sampler.adv" : "Simpler.adv");
        if (! tpl.existsAsFile())
        {
            errOut = "Could not find Ableton default " + juce::String (isSampler ? "Sampler.adv" : "Simpler.adv");
            return false;
        }

        auto root = loadGzipXml (tpl);
        if (root == nullptr)
        {
            errOut = "Failed parsing Ableton template " + tpl.getFileName();
            return false;
        }

        auto* sampleParts = findDescendantByTag (root.get(), "SampleParts");
        if (sampleParts == nullptr)
        {
            errOut = "Template missing <SampleParts>";
            return false;
        }
        sampleParts->deleteAllChildElements();

        const auto& fb = *req.buf;
        const juce::String relPath = "Samples/TN Vocal Sampler/" + wavFile.getFileName();

        const int effRoot = std::clamp (req.rootMidi - req.octaveShift * 12, 0, 127);
        const int fineInt = std::clamp ((int) std::lround (req.fineCents), -50, 50);

        if (req.playMode == PlayMode::SliceGaps && ! fb.activeSegments.empty())
        {
            if (isSampler)
            {
                // Multi-zone Sampler: one zone per detected vocal phrase mapped from C3 (48) upward!
                int zid = 0;
                for (const auto& seg : fb.activeSegments)
                {
                    const int key = std::clamp (seg.assignedMidiKey, 0, 127);
                    const int sliceDetune = req.snapPitch ? std::clamp ((int) std::lround (seg.snapSemi * 100.0f), -50, 50) : 0;
                    auto part = makeMultiSamplePartXml (
                        zid, "Slice " + juce::String (zid + 1) + " (" + midiNoteName (key) + ")",
                        key, key, key, sliceDetune,
                        seg.startSample, seg.endSample, fb.numSamples, fb.sampleRate,
                        req.loopOn, wavFile, relPath, {});
                    sampleParts->addChildElement (part.release());
                    zid++;
                }
                setManualParam (root.get(), "TransposeKey", 0.0);
                setManualParam (root.get(), "TransposeFine", 0.0);
            }
            else
            {
                // Simpler Slice Mode (PlaybackMode=2) with ManualSlicePoints at every vocal gap!
                std::vector<double> sliceSecs;
                for (const auto& seg : fb.activeSegments)
                    sliceSecs.push_back ((double) seg.startSample / std::max (8000.0, fb.sampleRate));

                auto part = makeMultiSamplePartXml (
                    0, wavFile.getFileNameWithoutExtension(),
                    0, 127, 60, 0,
                    0, fb.numSamples - 1, fb.numSamples, fb.sampleRate,
                    false, wavFile, relPath, sliceSecs);
                sampleParts->addChildElement (part.release());

                // Set Simpler PlaybackMode = 2 (Slice)
                for (auto* ch : root->getChildIterator())
                    if (auto* pm = findDescendantByTag (ch, "PlaybackMode"))
                        pm->setAttribute ("Value", "2");
                setManualParam (root.get(), "TransposeKey", 0.0);
                setManualParam (root.get(), "TransposeFine", 0.0);
            }
        }
        else
        {
            // Chromatic mode: exact start/end + root key + fine cent tuning!
            const int64_t endSamp = std::min<int64_t> (fb.numSamples - 1, req.startSample + std::max<int64_t> (256, req.lengthSamples));

            if (isSampler)
            {
                // Sampler displays RootKey & Detune directly on Sample tab!
                auto part = makeMultiSamplePartXml (
                    0, wavFile.getFileNameWithoutExtension(),
                    0, 127, effRoot, fineInt,
                    req.startSample, endSamp, fb.numSamples, fb.sampleRate,
                    req.loopOn, wavFile, relPath, {});
                sampleParts->addChildElement (part.release());
                setManualParam (root.get(), "TransposeKey", 0.0);
                setManualParam (root.get(), "TransposeFine", 0.0);
            }
            else
            {
                // Simpler: put root transpose directly on visible TransposeKey/TransposeFine AND SampleStart normalized!
                const int transp = std::clamp (60 - effRoot, -48, 48);
                auto part = makeMultiSamplePartXml (
                    0, wavFile.getFileNameWithoutExtension(),
                    0, 127, 60, 0,
                    req.startSample, endSamp, fb.numSamples, fb.sampleRate,
                    req.loopOn, wavFile, relPath, {});
                sampleParts->addChildElement (part.release());
                setManualParam (root.get(), "TransposeKey", (double) transp);
                setManualParam (root.get(), "TransposeFine", (double) fineInt);
                // Also set Simpler's LoopModulators/SampleStart (0..1 normalized) so the start flag lands right on the vocal!
                if (auto* lm = findDescendantByTag (root.get(), "LoopModulators"))
                    setManualParam (lm, "SampleStart", std::clamp ((double) req.startSample / (double) std::max (1, fb.numSamples), 0.0, 0.99));
            }
        }

        if (! saveGzipXml (*root, advFile))
        {
            errOut = "Failed writing .adv file";
            return false;
        }
        return true;
    }

    static bool buildGranulatorAdv (const ExportRequest& req, const juce::File& wavFile,
                                    const juce::File& advFile, juce::String& errOut)
    {
        auto tpl = findGranulatorTemplate();
        if (! tpl.existsAsFile())
        {
            errOut = "Granulator III/II pack not found in Factory Packs";
            return false;
        }

        auto root = loadGzipXml (tpl);
        if (root == nullptr)
        {
            errOut = "Failed parsing Granulator template";
            return false;
        }

        // Update SampleDrop FileRef to point to our exported WAV
        auto* fDrop = findDescendantByTag (root.get(), "MxDFullFileDrop");
        if (fDrop != nullptr)
        {
            if (auto* outerFR = fDrop->getChildByName ("FileRef"))
            {
                if (auto* innerFR = outerFR->getChildByName ("FileRef"))
                {
                    const juce::String fwdPath = wavFile.getFullPathName().replace ("\\", "/");
                    const juce::String relPath = "Samples/TN Vocal Sampler/" + wavFile.getFileName();
                    setChildValue (innerFR, "RelativePathType", "6");
                    setChildValue (innerFR, "RelativePath", relPath);
                    setChildValue (innerFR, "Path", fwdPath);
                    setChildValue (innerFR, "Type", "1");
                    setChildValue (innerFR, "LivePackName", "");
                    setChildValue (innerFR, "LivePackId", "");
                    setChildValue (innerFR, "OriginalFileSize", juce::String (wavFile.getSize()));
                    setChildValue (innerFR, "OriginalCrc", "0");
                }
            }
        }

        // Set Granulator III tuning, position, grain size, density, attack & release!
        const int effRoot = std::clamp (req.rootMidi - req.octaveShift * 12, 0, 127);
        const int transp = std::clamp (60 - effRoot, -24, 24);
        const double detuneSemi = std::clamp ((double) req.fineCents / 100.0, -1.0, 1.0);
        const double posPct = std::clamp ((double) req.startSample / (double) std::max (1, req.buf->numSamples) * 100.0, 0.0, 99.0);

        auto setMxdParam = [&] (const juce::String& paramName, double val) {
            std::function<void(juce::XmlElement*)> walk = [&] (juce::XmlElement* el) {
                if (el == nullptr) return;
                if (el->hasTagName ("MxDFloatParameter") || el->hasTagName ("MxDIntParameter"))
                {
                    if (auto* nm = el->getChildByName ("Name"))
                    {
                        if (nm->getStringAttribute ("Value") == paramName)
                        {
                            if (auto* t = el->getChildByName ("Timeable"))
                                setChildValue (t, "Manual", juce::String (val, 4));
                            return;
                        }
                    }
                }
                for (auto* ch : el->getChildIterator()) walk (ch);
            };
            walk (root.get());
        };

        setMxdParam ("Transpose", (double) transp);
        setMxdParam ("Detune", detuneSemi);
        setMxdParam ("Position", posPct);
        setMxdParam ("Grain Size", std::clamp ((double) req.grainSizeMs, 2.0, 2000.0));
        setMxdParam ("Density", std::clamp ((double) req.grainDensity, 2.0, 20.0));
        setMxdParam ("Env 1 Attack", std::clamp ((double) req.attackMs, 0.0, 60000.0));
        setMxdParam ("Env 1 Release", std::clamp ((double) req.releaseMs, 10.0, 30000.0));

        if (! saveGzipXml (*root, advFile))
        {
            errOut = "Failed writing Granulator .adv";
            return false;
        }
        return true;
    }

    // Sends a JSON command to Ableton Live's AbletonMCP Remote Script on 127.0.0.1:9877
    static juce::var sendAbletonRpc (const juce::String& type, const juce::DynamicObject::Ptr& paramsObj,
                                     bool& connectedOut, int timeoutMs = 2500)
    {
        connectedOut = false;
        juce::StreamingSocket sock;
        if (! sock.connect ("127.0.0.1", 9877, 350))
            return {};
        connectedOut = true;

        auto* reqObj = new juce::DynamicObject();
        reqObj->setProperty ("type", type);
        reqObj->setProperty ("params", juce::var (paramsObj.get()));
        const juce::String payload = juce::JSON::toString (juce::var (reqObj), true) + "\n";

        const int sent = sock.write (payload.toRawUTF8(), (int) payload.getNumBytesAsUTF8());
        if (sent <= 0) return {};

        juce::MemoryBlock resp;
        char buf[4096];
        const auto deadline = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
        while (juce::Time::getMillisecondCounter() < deadline)
        {
            const int ready = sock.waitUntilReady (true, 150);
            if (ready > 0)
            {
                const int n = sock.read (buf, sizeof (buf), false);
                if (n <= 0) break;
                resp.append (buf, (size_t) n);
                auto parsed = juce::JSON::parse (resp.toString());
                if (! parsed.isVoid())
                    return parsed;
            }
            else if (ready < 0)
            {
                break;
            }
        }
        return juce::JSON::parse (resp.toString());
    }

    static bool autoLoadInAbletonViaTcp (const juce::String& advFileName, const juce::String& trackName, juce::String& errOut)
    {
        // 1. Poll Ableton's User Library browser briefly so Live indexes the freshly written .adv
        juce::String foundUri;
        const juce::String stem = advFileName.upToLastOccurrenceOf (".", false, false);
        bool connected = false;

        for (int attempt = 0; attempt < 10 && foundUri.isEmpty(); ++attempt)
        {
            if (attempt > 0)
                juce::Thread::sleep (250);

            juce::DynamicObject::Ptr p (new juce::DynamicObject());
            p->setProperty ("path", "user_library/Presets/Instruments/TN Vocal Sampler");
            auto resp = sendAbletonRpc ("get_browser_items_at_path", p, connected, 2000);
            if (! connected)
            {
                errOut = "AbletonMCP not reachable";
                return false;
            }
            auto* resObj = resp.getProperty ("result", {}).getDynamicObject();
            if (resObj == nullptr)
                continue;
            if (auto* items = resObj->getProperty ("items").getArray())
            {
                for (const auto& item : *items)
                {
                    const auto nm = item.getProperty ("name", "").toString();
                    if (nm == advFileName || nm == stem)
                    {
                        foundUri = item.getProperty ("uri", "").toString();
                        break;
                    }
                }
            }
        }

        if (foundUri.isEmpty())
        {
            // Fallback deterministic URI for User Library folder
            foundUri = "query:UserLibrary#Presets:Instruments:TN%20Vocal%20Sampler:" + juce::URL::addEscapeChars (advFileName, false);
        }

        // 2. Create a new MIDI track at the end
        juce::DynamicObject::Ptr cp (new juce::DynamicObject());
        cp->setProperty ("index", -1);
        auto cResp = sendAbletonRpc ("create_midi_track", cp, connected, 3000);
        auto* cRes = cResp.getProperty ("result", {}).getDynamicObject();
        if (cRes == nullptr || ! cRes->hasProperty ("index"))
        {
            errOut = "Could not create MIDI track";
            return false;
        }
        const int trackIdx = (int) cRes->getProperty ("index");

        // 3. Name the new track
        {
            juce::DynamicObject::Ptr np (new juce::DynamicObject());
            np->setProperty ("track_index", trackIdx);
            np->setProperty ("name", trackName);
            sendAbletonRpc ("set_track_name", np, connected, 2000);
        }

        // 4. Load the newly generated Simpler / Sampler / Granulator preset onto the track!
        //    (Allow up to 15s for Max for Live Granulator III cold-load!)
        {
            juce::DynamicObject::Ptr lp (new juce::DynamicObject());
            lp->setProperty ("track_index", trackIdx);
            lp->setProperty ("uri", foundUri);
            auto lResp = sendAbletonRpc ("load_instrument_or_effect", lp, connected, 15000);
            if (lResp.getProperty ("status", "").toString() == "success")
                return true;
        }

        errOut = "Load command returned non-success";
        return false;
    }
};

} // namespace vocal
