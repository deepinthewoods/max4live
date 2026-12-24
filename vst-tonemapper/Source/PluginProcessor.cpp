#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cmath>

namespace {
constexpr float kPresetBypassThresh = 124.5f;
constexpr float kMinAttackMs = 1.0f;
constexpr float kMaxAttackMs = 4000.0f;
}

ToneMapperAudioProcessor::ToneMapperAudioProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createParameterLayout())
{
    formatManager.addFormat (std::make_unique<juce::VST3PluginFormat>());
    oscConnected = oscSender.connect ("127.0.0.1", 53280);

    for (const char* pid : { "d1", "d2", "d3", "d4", "mode", "interp", "snap_disc", "attack", "pad_assist" })
        apvts.addParameterListener (pid, this);

    // Auto-load a clean open bank on startup if present
    auto banks = scanAvailableBanks();
    if (! banks.isEmpty())
    {
        juce::File pick = banks.getFirst();
        for (const auto& f : banks)
        {
            if (f.getFileName().containsIgnoreCase ("Dexed_Aquanode_CC0"))
            {
                pick = f;
                break;
            }
        }
        loadBankFile (pick);
    }

    startTimerHz (60);
}

ToneMapperAudioProcessor::~ToneMapperAudioProcessor()
{
    stopTimer();
    for (const char* pid : { "d1", "d2", "d3", "d4", "mode", "interp", "snap_disc", "attack", "pad_assist" })
        apvts.removeParameterListener (pid, this);
    unloadChildVST3();
}

juce::AudioProcessorValueTreeState::ParameterLayout ToneMapperAudioProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    auto pctRange = juce::NormalisableRange<float> (0.0f, 1.0f, 0.0001f);
    params.push_back (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "d1", 1 }, "D1", pctRange, 0.5f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "d2", 1 }, "D2", pctRange, 0.5f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "d3", 1 }, "D3", pctRange, 0.5f));
    params.push_back (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "d4", 1 }, "D4", pctRange, 0.5f));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "mode", 1 }, "Mapping Mode",
        juce::StringArray { "UMAP 4D", "Musical 4D", "Hybrid 2+2", "Att / Sus", "2D UMAP", "2D Env/Brt" },
        2));

    params.push_back (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "interp", 1 }, "Interpolate", false));
    params.push_back (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "snap_disc", 1 }, "Snap Discrete", true));

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "attack", 1 }, "Attack Override",
        juce::NormalisableRange<float> (0.0f, 127.0f, 0.1f), 127.0f));
    params.push_back (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "pad_assist", 1 }, "Pad Assist", true));

    return { params.begin(), params.end() };
}

float ToneMapperAudioProcessor::attackDialToMs (float raw0to127)
{
    float norm = juce::jlimit (0.0f, 1.0f, raw0to127 / 124.0f);
    return kMinAttackMs * std::pow (kMaxAttackMs / kMinAttackMs, norm);
}

juce::String ToneMapperAudioProcessor::formatAttackReadout (float raw0to127)
{
    if (raw0to127 >= kPresetBypassThresh) return "PRESET";
    float ms = attackDialToMs (raw0to127);
    if (ms < 10.0f) return juce::String (ms, 1) + " ms";
    if (ms < 1000.0f) return juce::String (juce::roundToInt (ms)) + " ms";
    return juce::String (ms / 1000.0f, 2) + " s";
}

void ToneMapperAudioProcessor::parameterChanged (const juce::String& parameterID, float)
{
    if (parameterID == "attack" || parameterID == "pad_assist")
    {
        attackDirty.store (true, std::memory_order_relaxed);
        return;
    }
    if (parameterID == "mode" || parameterID == "interp" || parameterID == "snap_disc")
    {
        toneMapForce.store (true, std::memory_order_relaxed);
        toneMapDirty.store (true, std::memory_order_relaxed);
        return;
    }
    if ((parameterID == "d3" || parameterID == "d4") && isActiveMode2D())
        return;

    toneMapDirty.store (true, std::memory_order_relaxed);
}

void ToneMapperAudioProcessor::timerCallback()
{
    if (toneMapDirty.exchange (false, std::memory_order_relaxed))
    {
        bool force = toneMapForce.exchange (false, std::memory_order_relaxed);
        applyToneMap (force);
    }
    if (attackDirty.exchange (false, std::memory_order_relaxed))
    {
        applyAttackOverride();
    }
}

void ToneMapperAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    currentBlockSize  = samplesPerBlock > 0 ? samplesPerBlock : 512;
    swellEnv = 1.0f;
    swellRising = false;
    samplesSinceLastOnset = (int) currentSampleRate;

    const juce::SpinLock::ScopedLockType sl (hostLock);
    if (hostedPlugin != nullptr)
    {
        hostedPlugin->setPlayConfigDetails (getTotalNumInputChannels(), getTotalNumOutputChannels(),
                                            currentSampleRate, currentBlockSize);
        hostedPlugin->prepareToPlay (currentSampleRate, currentBlockSize);
    }
}

void ToneMapperAudioProcessor::releaseResources()
{
    const juce::SpinLock::ScopedLockType sl (hostLock);
    if (hostedPlugin != nullptr)
        hostedPlugin->releaseResources();
}

bool ToneMapperAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void ToneMapperAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    // Detect MIDI Note-On for built-in Latch-safe Attack Override onset swell VCA
    const float attRaw = apvts.getRawParameterValue ("attack")->load (std::memory_order_relaxed);
    const bool swellActive = (attRaw < kPresetBypassThresh);
    const float targetMs = swellActive ? attackDialToMs (attRaw) : 0.0f;
    const bool useAudioSwell = swellActive && (targetMs > 15.0f);
    const int debounceSamples = (int) (0.045 * currentSampleRate);

    bool triggerOnset = false;
    if (useAudioSwell)
    {
        for (const auto metadata : midiMessages)
        {
            const auto msg = metadata.getMessage();
            if (msg.isNoteOn() && msg.getVelocity() > 0)
            {
                if (samplesSinceLastOnset >= debounceSamples)
                {
                    triggerOnset = true;
                    samplesSinceLastOnset = 0;
                }
                break;
            }
        }
    }
    samplesSinceLastOnset = std::min (samplesSinceLastOnset + buffer.getNumSamples(), (int) (currentSampleRate * 10.0));

    // Process hosted child VST3 synth
    {
        const juce::SpinLock::ScopedTryLockType tl (hostLock);
        if (tl.isLocked() && hostedPlugin != nullptr)
        {
            hostedPlugin->setPlayHead (getPlayHead());
            hostedPlugin->processBlock (buffer, midiMessages);
        }
    }

    // Apply quadratic musical swell VCA (bit-exact 1.0 pass-through when PRESET or <= 15 ms!)
    const int numSamples = buffer.getNumSamples();
    const int numCh = buffer.getNumChannels();
    if (! useAudioSwell)
    {
        if (swellEnv < 0.9999f)
        {
            const float step = 1.0f / std::max (1.0f, (float) (0.008 * currentSampleRate));
            for (int i = 0; i < numSamples; ++i)
            {
                swellEnv = std::min (1.0f, swellEnv + step);
                float g = swellEnv * swellEnv;
                for (int ch = 0; ch < numCh; ++ch)
                    buffer.getWritePointer (ch)[i] *= g;
            }
        }
        swellRising = false;
    }
    else
    {
        if (triggerOnset)
        {
            swellEnv = 0.0f;
            swellInc = 1.0f / std::max (1.0f, (float) ((targetMs * 0.001) * currentSampleRate));
            swellRising = true;
        }
        if (swellRising)
        {
            for (int i = 0; i < numSamples; ++i)
            {
                swellEnv = std::min (1.0f, swellEnv + swellInc);
                float g = swellEnv * swellEnv;
                for (int ch = 0; ch < numCh; ++ch)
                    buffer.getWritePointer (ch)[i] *= g;
                if (swellEnv >= 1.0f)
                {
                    swellRising = false;
                    break;
                }
            }
        }
    }

    // Peak meter for UI
    float pk = 0.0f;
    for (int ch = 0; ch < numCh; ++ch)
        pk = std::max (pk, buffer.getMagnitude (ch, 0, numSamples));
    float prev = outputMeterLevel.load (std::memory_order_relaxed);
    outputMeterLevel.store (pk > prev ? pk : prev * 0.88f, std::memory_order_relaxed);
}

juce::File ToneMapperAudioProcessor::getDefaultBanksDirectory() const
{
    juce::File devBanks ("C:/Users/gubernetic/Documents/Ableton/desktop composing/tone-mapper/banks");
    if (devBanks.isDirectory()) return devBanks;
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
}

juce::Array<juce::File> ToneMapperAudioProcessor::scanAvailableBanks() const
{
    juce::Array<juce::File> out;
    auto dir = getDefaultBanksDirectory();
    if (dir.isDirectory())
    {
        dir.findChildFiles (out, juce::File::findFiles, false, "*_tonemap.json");
        out.sort();
    }
    return out;
}

bool ToneMapperAudioProcessor::loadBankFile (const juce::File& file)
{
    juce::String err;
    if (! bank.loadFromFile (file, err))
    {
        statusText = "Bank error: " + err;
        return false;
    }
    loadedBankPath = file.getFullPathName();
    currentPresetIdx = -1;
    bindHostedParameters();
    statusText = "Loaded " + juce::String ((int) bank.presets.size()) + " presets (" + bank.bankFileName + ")";
    toneMapForce.store (true, std::memory_order_relaxed);
    toneMapDirty.store (true, std::memory_order_relaxed);
    return true;
}

bool ToneMapperAudioProcessor::loadChildVST3 (const juce::File& vst3File, juce::String& errorOut)
{
    if (! vst3File.exists())
    {
        errorOut = "VST3 file not found: " + vst3File.getFullPathName();
        return false;
    }

    juce::OwnedArray<juce::PluginDescription> descs;
    for (int i = 0; i < formatManager.getNumFormats(); ++i)
    {
        auto* fmt = formatManager.getFormat (i);
        if (fmt->fileMightContainThisPluginType (vst3File.getFullPathName()))
        {
            fmt->findAllTypesForFile (descs, vst3File.getFullPathName());
            if (! descs.isEmpty()) break;
        }
    }
    if (descs.isEmpty())
    {
        errorOut = "No loadable VST3 instrument found in " + vst3File.getFileName();
        return false;
    }

    auto inst = formatManager.createPluginInstance (*descs[0], currentSampleRate, currentBlockSize, errorOut);
    if (inst == nullptr)
        return false;

    inst->setPlayConfigDetails (getTotalNumInputChannels(), getTotalNumOutputChannels(),
                                currentSampleRate, currentBlockSize);
    inst->prepareToPlay (currentSampleRate, currentBlockSize);

    {
        const juce::SpinLock::ScopedLockType sl (hostLock);
        hostedPlugin = std::move (inst);
    }

    hostedSynthName = descs[0]->name;
    hostedSynthPath = vst3File.getFullPathName();
    bindHostedParameters();

    // Auto-match a matching bank if available
    auto banks = scanAvailableBanks();
    auto lowName = hostedSynthName.toLowerCase();
    for (const auto& bf : banks)
    {
        auto bLow = bf.getFileName().toLowerCase();
        if ((lowName.contains ("dexed") && bLow.contains ("dexed_all"))
            || (lowName.contains ("surge") && bLow.contains ("surgext"))
            || (lowName.contains ("vital") && bLow.contains ("vital_all"))
            || (lowName.contains ("braaass") && bLow.contains ("se_braaass"))
            || (lowName.contains ("striiiings") && bLow.contains ("se_striiiings")))
        {
            loadBankFile (bf);
            break;
        }
    }

    statusText = "Hosted: " + hostedSynthName + " (" + juce::String ((int) boundBankParams.size()) + " bound params)";
    toneMapForce.store (true, std::memory_order_relaxed);
    toneMapDirty.store (true, std::memory_order_relaxed);
    return true;
}

void ToneMapperAudioProcessor::unloadChildVST3()
{
    const juce::SpinLock::ScopedLockType sl (hostLock);
    boundBankParams.clear();
    hostedParamByName.clear();
    hostedPlugin.reset();
    hostedSynthName.clear();
    hostedSynthPath.clear();
}

void ToneMapperAudioProcessor::bindHostedParameters()
{
    boundBankParams.clear();
    hostedParamByName.clear();
    if (hostedPlugin == nullptr) return;

    for (auto* p : hostedPlugin->getParameters())
    {
        if (p == nullptr) continue;
        auto key = p->getName (128).trim().toLowerCase().toStdString();
        if (! key.empty() && hostedParamByName.find (key) == hostedParamByName.end())
            hostedParamByName[key] = p;
    }

    for (size_t i = 0; i < bank.paramNames.size(); ++i)
    {
        auto key = bank.paramNames[i].trim().toLowerCase().toStdString();
        auto it = hostedParamByName.find (key);
        if (it != hostedParamByName.end())
            boundBankParams.emplace_back ((int) i, it->second);
    }
}

std::array<juce::String, 4> ToneMapperAudioProcessor::getActiveAxisLabels() const
{
    int mi = juce::jlimit (0, 5, (int) std::round (apvts.getRawParameterValue ("mode")->load()));
    if (bank.hasMode[(size_t) mi])
        return bank.modes[(size_t) mi].axes;
    static const std::array<std::array<juce::String, 4>, 6> kFallback {{
        { "Dim 1", "Dim 2", "Dim 3", "Dim 4" },
        { "Env", "Bright", "Char", "Move" },
        { "Timb X", "Timb Y", "Env", "Move" },
        { "Att X", "Att Y", "Sus X", "Sus Y" },
        { "Map X", "Map Y", "-", "-" },
        { "Env", "Bright", "-", "-" },
    }};
    return kFallback[(size_t) mi];
}

bool ToneMapperAudioProcessor::isActiveMode2D() const
{
    int mi = juce::jlimit (0, 5, (int) std::round (apvts.getRawParameterValue ("mode")->load()));
    if (mi >= 4) return true;
    return bank.hasMode[(size_t) mi] && bank.modes[(size_t) mi].dims == 2;
}

void ToneMapperAudioProcessor::applyToneMap (bool force)
{
    if (bank.presets.empty()) return;

    int mi = juce::jlimit (0, 5, (int) std::round (apvts.getRawParameterValue ("mode")->load()));
    std::array<float, 4> q {
        apvts.getRawParameterValue ("d1")->load(),
        apvts.getRawParameterValue ("d2")->load(),
        apvts.getRawParameterValue ("d3")->load(),
        apvts.getRawParameterValue ("d4")->load(),
    };
    bool interpOn  = apvts.getRawParameterValue ("interp")->load() > 0.5f;
    bool snapDisc  = apvts.getRawParameterValue ("snap_disc")->load() > 0.5f;

    auto res = bank.query (mi, q, currentPresetIdx, interpOn, snapDisc, force);
    if (! res.valid) return;

    currentPresetIdx = res.anchorIdx;
    statusText = res.statusText;
    const auto& anchor = bank.presets[(size_t) res.anchorIdx];

    if (bank.recallMode == "surge_osc")
    {
        if (oscConnected && anchor.path.isNotEmpty())
            oscSender.send ("/patch/load", anchor.path);
        return;
    }

    if (bank.recallMode == "params" && hostedPlugin != nullptr && ! boundBankParams.empty())
    {
        for (const auto& bp : boundBankParams)
        {
            const int vi = bp.first;
            auto* param = bp.second;
            const bool isDisc = (vi < (int) bank.discreteMask.size() && bank.discreteMask[(size_t) vi]);
            float outVal = 0.0f;
            if (! res.isMorph || (snapDisc && isDisc))
            {
                outVal = bank.getNormalizedParamValue (res.indices[0], vi);
            }
            else
            {
                for (size_t k = 0; k < res.indices.size(); ++k)
                    outVal += res.weights[k] * bank.getNormalizedParamValue (res.indices[k], vi);
            }
            param->setValue (juce::jlimit (0.0f, 1.0f, outVal));
        }
        // Re-apply Attack Override if active
        if (apvts.getRawParameterValue ("attack")->load() < kPresetBypassThresh)
            applyAttackOverride();
    }
}

void ToneMapperAudioProcessor::applyAttackOverride()
{
    if (hostedPlugin == nullptr) return;
    float raw = apvts.getRawParameterValue ("attack")->load();
    if (raw >= kPresetBypassThresh)
    {
        // Re-apply current preset to restore exact original synth envelope!
        if (bank.recallMode == "params" && currentPresetIdx >= 0)
            applyToneMap (true);
        return;
    }

    float ms = attackDialToMs (raw);
    auto lowName = hostedSynthName.toLowerCase();

    // Direct Dexed FM calibrated rate override (carrier-safe via R = 89.6 - 19.93*log10(ms))
    if (lowName.contains ("dexed"))
    {
        float r1 = (ms <= 2.0f) ? 1.0f : juce::jlimit (17.0f, 99.0f, 89.6f - 19.93f * std::log10 (ms)) / 99.0f;
        for (int op = 1; op <= 6; ++op)
        {
            auto it = hostedParamByName.find ("op" + std::to_string (op) + " eg rate 1");
            if (it != hostedParamByName.end())
                it->second->setValue (r1);
        }
    }
    else if (lowName.contains ("vital"))
    {
        float norm = (ms <= 1.05f) ? 0.0f : std::pow (juce::jlimit (0.0f, 1.0f, ms / 32000.0f), 0.25f);
        if (auto it = hostedParamByName.find ("envelope 1 attack"); it != hostedParamByName.end())
            it->second->setValue (norm);
        if (auto it = hostedParamByName.find ("envelope 1 attack power"); it != hostedParamByName.end())
            it->second->setValue (0.5f);
    }
    // Note: For sample-based/UJAM/any VST3 without raw amp attack, processBlock()'s quadratic
    // onset-swell VCA automatically shapes the attack smoothly with zero latency!
}

void ToneMapperAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("bankPath", loadedBankPath, nullptr);
    state.setProperty ("hostedSynthPath", hostedSynthPath, nullptr);
    if (hostedPlugin != nullptr)
    {
        juce::MemoryBlock childState;
        hostedPlugin->getStateInformation (childState);
        state.setProperty ("hostedSynthState", childState.toBase64Encoding(), nullptr);
    }
    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void ToneMapperAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary (data, sizeInBytes))
    {
        auto tree = juce::ValueTree::fromXml (*xml);
        if (tree.isValid())
        {
            auto bPath = tree.getProperty ("bankPath").toString();
            auto sPath = tree.getProperty ("hostedSynthPath").toString();
            auto sState = tree.getProperty ("hostedSynthState").toString();
            apvts.replaceState (tree);
            if (bPath.isNotEmpty() && juce::File (bPath).existsAsFile())
                loadBankFile (juce::File (bPath));
            if (sPath.isNotEmpty() && juce::File (sPath).exists())
            {
                juce::String err;
                if (loadChildVST3 (juce::File (sPath), err) && sState.isNotEmpty() && hostedPlugin != nullptr)
                {
                    juce::MemoryBlock mb;
                    if (mb.fromBase64Encoding (sState))
                        hostedPlugin->setStateInformation (mb.getData(), (int) mb.getSize());
                }
            }
        }
    }
}

juce::AudioProcessorEditor* ToneMapperAudioProcessor::createEditor()
{
    return new ToneMapperAudioProcessorEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new ToneMapperAudioProcessor();
}
