#include "AttackOverrideProcessor.h"
#include "AttackOverrideEditor.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr float kPresetThresh = 124.5f;
constexpr float kMinMs = 1.0f;
constexpr float kMaxMs = 4000.0f;
constexpr float kPadAssistStartMs = 250.0f;

// Exact Yamaha DX7 / Dexed 32 algorithms -> 1-based carrier OP numbers (0 terminated)
const std::array<std::array<int, 6>, 32> kDx7Carriers {{
    {1,3,0,0,0,0}, {1,3,0,0,0,0}, {1,4,0,0,0,0}, {1,4,0,0,0,0},
    {1,3,5,0,0,0}, {1,3,5,0,0,0}, {1,3,0,0,0,0}, {1,3,0,0,0,0},
    {1,3,0,0,0,0}, {1,4,0,0,0,0}, {1,4,0,0,0,0}, {1,3,0,0,0,0},
    {1,3,0,0,0,0}, {1,3,0,0,0,0}, {1,3,0,0,0,0}, {1,0,0,0,0,0},
    {1,0,0,0,0,0}, {1,0,0,0,0,0}, {1,4,5,0,0,0}, {1,2,4,0,0,0},
    {1,2,4,5,0,0}, {1,3,4,5,0,0}, {1,2,4,5,0,0}, {1,2,3,4,5,0},
    {1,2,3,4,5,0}, {1,2,4,0,0,0}, {1,2,4,0,0,0}, {1,3,6,0,0,0},
    {1,2,3,5,0,0}, {1,2,3,6,0,0}, {1,2,3,4,5,0}, {1,2,3,4,5,6}
}};

bool isDx7Carrier (int algIdx, int op1to6)
{
    const auto& row = kDx7Carriers[(size_t) std::clamp (algIdx, 0, 31)];
    for (int c : row)
        if (c == op1to6) return true;
    return false;
}
} // namespace

AttackOverrideProcessor::AttackOverrideProcessor()
    : AudioProcessor (BusesProperties()
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "AttackOverrideState", createParameterLayout())
{
    // Pure VST3 child hosting only (zero VST2 SDK!)
    formatManager.addFormat (std::make_unique<juce::VST3PluginFormat>());

    for (auto* id : { "attack", "pad_assist", "track_filter", "engine_mode" })
        apvts.addParameterListener (id, this);

    startTimerHz (30);
}

AttackOverrideProcessor::~AttackOverrideProcessor()
{
    stopTimer();
    for (auto* id : { "attack", "pad_assist", "track_filter", "engine_mode" })
        apvts.removeParameterListener (id, this);
    unloadChildVST3();
}

juce::AudioProcessorValueTreeState::ParameterLayout AttackOverrideProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "attack", 1 }, "Attack",
        juce::NormalisableRange<float> (0.0f, 127.0f, 0.1f), 127.0f));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "pad_assist", 1 }, "Pad Assist", true));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "track_filter", 1 }, "Track Filter", true));

    params.push_back (std::make_unique<juce::AudioParameterChoice> (
        juce::ParameterID { "engine_mode", 1 }, "Engine",
        juce::StringArray { "Auto", "Synth Params", "Audio Swell" }, 0));

    return { params.begin(), params.end() };
}

float AttackOverrideProcessor::dialToMs (float raw0to127)
{
    const float norm = std::clamp (raw0to127 / 124.0f, 0.0f, 1.0f);
    return kMinMs * std::pow (kMaxMs / kMinMs, norm);
}

juce::String AttackOverrideProcessor::formatReadout (float raw0to127)
{
    if (raw0to127 >= kPresetThresh)
        return "PRESET";
    const float ms = dialToMs (raw0to127);
    if (ms < 10.0f)   return juce::String (ms, 1) + " ms";
    if (ms < 1000.0f) return juce::String ((int) std::lround (ms)) + " ms";
    return juce::String (ms / 1000.0f, 2) + " s";
}

bool AttackOverrideProcessor::isBypassedPreset() const
{
    return apvts.getRawParameterValue ("attack")->load (std::memory_order_relaxed) >= kPresetThresh;
}

float AttackOverrideProcessor::msToDexedRate1Norm (float ms)
{
    if (ms <= 2.0f) return 1.0f;
    const float r1 = std::clamp (89.6f - 19.93f * std::log10 (ms), 17.0f, 99.0f);
    return r1 / 99.0f;
}

float AttackOverrideProcessor::msToVitalNorm (float ms)
{
    if (ms <= 1.05f) return 0.0f;
    return std::clamp (std::pow (std::clamp (ms / 32000.0f, 0.0f, 1.0f), 0.25f), 0.0f, 1.0f);
}

float AttackOverrideProcessor::msToSurgeNorm (float ms)
{
    const float sec = std::clamp (ms / 1000.0f, 0.0039f, 32.0f);
    return std::clamp ((std::log2 (sec) + 8.0f) / 13.0f, 0.0f, 1.0f);
}

float AttackOverrideProcessor::msToGenericNorm (float ms)
{
    if (ms <= 1.05f) return 0.0f;
    return std::clamp (std::log (std::max (1.0f, ms)) / std::log (8000.0f), 0.0f, 1.0f);
}

void AttackOverrideProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = (sampleRate > 1000.0) ? sampleRate : 44100.0;
    currentBlockSize  = (samplesPerBlock > 0) ? samplesPerBlock : 512;
    swellEnv = 1.0f;
    swellInc = 0.0f;
    swellRising = false;
    samplesSinceLastOnset = (int) currentSampleRate;
    silentSampleRun = (int) currentSampleRate;
    liveSwellGainAtomic.store (1.0f, std::memory_order_relaxed);

    const juce::SpinLock::ScopedLockType sl (hostLock);
    if (hostedPlugin != nullptr)
    {
        hostedPlugin->setPlayConfigDetails (0, getTotalNumOutputChannels(), currentSampleRate, currentBlockSize);
        hostedPlugin->prepareToPlay (currentSampleRate, currentBlockSize);
    }
}

void AttackOverrideProcessor::releaseResources()
{
    const juce::SpinLock::ScopedLockType sl (hostLock);
    if (hostedPlugin != nullptr)
        hostedPlugin->releaseResources();
}

bool AttackOverrideProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void AttackOverrideProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    // Detect incoming Note-On for Latch-safe Audio Swell VCA before child plugin may consume midiMessages
    bool noteOnArrived = false;
    for (const auto m : midiMessages)
    {
        if (m.getMessage().isNoteOn())
        {
            noteOnArrived = true;
            break;
        }
    }

    {
        const juce::SpinLock::ScopedTryLockType sl (hostLock);
        if (sl.isLocked() && hostedPlugin != nullptr)
        {
            hostedPlugin->setPlayHead (getPlayHead());
            hostedPlugin->processBlock (buffer, midiMessages);
        }
        else
        {
            buffer.clear();
        }
    }

    const int numSamples = buffer.getNumSamples();
    const int numCh = buffer.getNumChannels();
    const bool useSwell = audioSwellActive.load (std::memory_order_relaxed);

    if (! useSwell)
    {
        swellEnv = 1.0f;
        swellRising = false;
        liveSwellGainAtomic.store (1.0f, std::memory_order_relaxed);
        return;
    }

    const float ms = std::max (1.0f, audioSwellMs.load (std::memory_order_relaxed));
    const int graceSamples = (int) (0.020 * currentSampleRate); // 20 ms chord grace
    const int silenceThreshSamples = (int) (0.025 * currentSampleRate);

    auto triggerSwell = [&]() {
        if (samplesSinceLastOnset > graceSamples)
        {
            swellEnv = 0.0f;
            swellInc = 1.0f / std::max (1.0f, (float) (ms * 0.001 * currentSampleRate));
            swellRising = true;
            samplesSinceLastOnset = 0;
        }
    };

    if (noteOnArrived)
        triggerSwell();

    for (int s = 0; s < numSamples; ++s)
    {
        float peak = 0.0f;
        for (int ch = 0; ch < numCh; ++ch)
            peak = std::max (peak, std::abs (buffer.getSample (ch, s)));

        if (peak < 0.0015f)
        {
            silentSampleRun++;
        }
        else
        {
            // Also catch Latch/Phrase audio onsets emerging out of silence!
            if (silentSampleRun > silenceThreshSamples)
                triggerSwell();
            silentSampleRun = 0;
        }

        float gain = 1.0f;
        if (swellRising)
        {
            swellEnv += swellInc;
            if (swellEnv >= 1.0f)
            {
                swellEnv = 1.0f;
                swellRising = false;
            }
            gain = swellEnv * swellEnv; // quadratic musical swell curve
        }

        if (gain < 0.9999f)
        {
            for (int ch = 0; ch < numCh; ++ch)
                buffer.setSample (ch, s, buffer.getSample (ch, s) * gain);
        }

        samplesSinceLastOnset++;
    }

    liveSwellGainAtomic.store (swellRising ? (swellEnv * swellEnv) : 1.0f, std::memory_order_relaxed);
}

void AttackOverrideProcessor::parameterChanged (const juce::String&, float)
{
    overrideDirty.store (true, std::memory_order_release);
}

void AttackOverrideProcessor::timerCallback()
{
    if (overrideDirty.exchange (false, std::memory_order_acq_rel))
        applyOverride();

    // Every ~250 ms (every 8th tick at 30 Hz), check if external preset switched inside child VST3 UI
    if (++pollTickCounter >= 8)
    {
        pollTickCounter = 0;
        pollExternalPresetChange();
    }
}

void AttackOverrideProcessor::unloadChildVST3()
{
    restoreAllTracked();
    std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
    {
        const juce::SpinLock::ScopedLockType sl (hostLock);
        oldPlugin = std::move (hostedPlugin);
    }
    tracked.clear();
    algParam = nullptr;
    lastAlgVal = -1.0f;
    synthKind = SynthKind::None;
    hostedPluginName.clear();
    hostedPluginPath.clear();
    audioSwellActive.store (false, std::memory_order_relaxed);
    oldPlugin.reset();
    statusText = "No VST3 loaded — click Load VST3...";
}

bool AttackOverrideProcessor::loadChildVST3 (const juce::File& vst3File, juce::String& errorOut)
{
    if (! vst3File.exists())
    {
        errorOut = "VST3 file not found: " + vst3File.getFullPathName();
        return false;
    }

    juce::OwnedArray<juce::PluginDescription> descs;
    for (int i = 0; i < formatManager.getNumFormats(); ++i)
        formatManager.getFormat (i)->findAllTypesForFile (descs, vst3File.getFullPathName());

    if (descs.isEmpty())
    {
        errorOut = "No VST3 plugin found inside " + vst3File.getFileName();
        return false;
    }

    juce::String loadErr;
    auto instance = formatManager.createPluginInstance (*descs[0], currentSampleRate, currentBlockSize, loadErr);
    if (instance == nullptr)
    {
        errorOut = "Failed to instantiate VST3: " + loadErr;
        return false;
    }

    instance->setPlayConfigDetails (0, getTotalNumOutputChannels(), currentSampleRate, currentBlockSize);
    instance->prepareToPlay (currentSampleRate, currentBlockSize);

    std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
    {
        const juce::SpinLock::ScopedLockType sl (hostLock);
        oldPlugin = std::move (hostedPlugin);
        hostedPlugin = std::move (instance);
    }
    oldPlugin.reset();

    hostedPluginName = descs[0]->name;
    hostedPluginPath = vst3File.getFullPathName();

    detectAndBindChildParams();
    applyOverride();
    return true;
}

void AttackOverrideProcessor::addTracked (const std::string& key, juce::AudioProcessorParameter* p)
{
    if (p == nullptr) return;
    TrackedParam tp;
    tp.param = p;
    tp.key = key;
    tp.name = p->getName (128).toStdString();
    tp.baseVal = p->getValue();
    tp.lastWritten = -1.0f;
    tp.hasWritten = false;
    tracked[key] = std::move (tp);
}

void AttackOverrideProcessor::writeTracked (const std::string& key, float normVal)
{
    auto it = tracked.find (key);
    if (it == tracked.end() || it->second.param == nullptr) return;
    const float v = std::clamp (normVal, 0.0f, 1.0f);
    if (it->second.hasWritten && std::abs (it->second.lastWritten - v) < 1e-5f) return;
    it->second.param->setValue (v);
    it->second.lastWritten = v;
    it->second.hasWritten = true;
}

void AttackOverrideProcessor::restoreOne (const std::string& key)
{
    auto it = tracked.find (key);
    if (it == tracked.end() || it->second.param == nullptr || ! it->second.hasWritten) return;
    it->second.param->setValue (std::clamp (it->second.baseVal, 0.0f, 1.0f));
    it->second.hasWritten = false;
    it->second.lastWritten = -1.0f;
}

void AttackOverrideProcessor::restoreAllTracked()
{
    for (auto& kv : tracked)
    {
        if (kv.second.param != nullptr && kv.second.hasWritten)
        {
            kv.second.param->setValue (std::clamp (kv.second.baseVal, 0.0f, 1.0f));
            kv.second.hasWritten = false;
            kv.second.lastWritten = -1.0f;
        }
    }
}

void AttackOverrideProcessor::rescanBaseline()
{
    restoreAllTracked();
    if (hostedPlugin != nullptr)
    {
        detectAndBindChildParams();
        applyOverride();
    }
}

void AttackOverrideProcessor::detectAndBindChildParams()
{
    tracked.clear();
    algParam = nullptr;
    lastAlgVal = -1.0f;
    synthKind = SynthKind::None;

    if (hostedPlugin == nullptr)
        return;

    struct Entry {
        juce::AudioProcessorParameter* param;
        juce::String name;
        juce::String low;
    };
    std::vector<Entry> all;
    std::unordered_map<std::string, juce::AudioProcessorParameter*> byLow;

    for (auto* p : hostedPlugin->getParameters())
    {
        if (p == nullptr) continue;
        const juce::String nm = p->getName (128).trim();
        const juce::String lo = nm.toLowerCase();
        if (lo.isEmpty() || lo.startsWith ("midi cc ")) continue;
        all.push_back ({ p, nm, lo });
        if (byLow.find (lo.toStdString()) == byLow.end())
            byLow[lo.toStdString()] = p;
    }

    auto findExact = [&] (std::initializer_list<const char*> candidates) -> juce::AudioProcessorParameter* {
        for (const char* c : candidates)
        {
            auto it = byLow.find (c);
            if (it != byLow.end()) return it->second;
        }
        return nullptr;
    };

    const juce::String nmLow = hostedPluginName.toLowerCase();

    // 1. Dexed (DX7 32-algorithm carrier-aware v2)
    if (nmLow.contains ("dexed") || byLow.count ("op1 eg rate1"))
    {
        algParam = findExact ({ "algorithm" });
        int ops = 0;
        for (int op = 1; op <= 6; ++op)
        {
            const std::string pfx = "op" + std::to_string (op) + " eg ";
            auto* r1 = findExact ({ (pfx + "rate1").c_str(), (pfx + "rate 1").c_str() });
            if (r1 != nullptr)
            {
                ops++;
                addTracked ("r1_" + std::to_string (op), r1);
                addTracked ("r2_" + std::to_string (op), findExact ({ (pfx + "rate2").c_str(), (pfx + "rate 2").c_str() }));
                addTracked ("r3_" + std::to_string (op), findExact ({ (pfx + "rate3").c_str(), (pfx + "rate 3").c_str() }));
                addTracked ("l1_" + std::to_string (op), findExact ({ (pfx + "level1").c_str(), (pfx + "level 1").c_str() }));
                addTracked ("l2_" + std::to_string (op), findExact ({ (pfx + "level2").c_str(), (pfx + "level 2").c_str() }));
                addTracked ("l3_" + std::to_string (op), findExact ({ (pfx + "level3").c_str(), (pfx + "level 3").c_str() }));
                addTracked ("l4_" + std::to_string (op), findExact ({ (pfx + "level4").c_str(), (pfx + "level 4").c_str() }));
            }
        }
        if (ops > 0)
        {
            synthKind = SynthKind::Dexed;
            statusText = hostedPluginName + " — Dexed DX7 Carrier-Aware v2 (" + juce::String (ops) + " OPs)";
            return;
        }
    }

    // 2. Vital (exact 32*norm^4 curve + Attack Power linear + Env 2 filter)
    if (nmLow.contains ("vital") || findExact ({ "envelope 1 attack", "env 1 attack" }) != nullptr)
    {
        auto* e1a = findExact ({ "envelope 1 attack", "env 1 attack", "env_1_attack" });
        if (e1a != nullptr)
        {
            synthKind = SynthKind::Vital;
            addTracked ("a_att",  e1a);
            addTracked ("a_pow",  findExact ({ "envelope 1 attack power", "env 1 attack power", "env_1_attack_power" }));
            addTracked ("a_dec",  findExact ({ "envelope 1 decay", "env 1 decay", "env_1_decay" }));
            addTracked ("a_sus",  findExact ({ "envelope 1 sustain", "env 1 sustain", "env_1_sustain" }));
            addTracked ("f_att",  findExact ({ "envelope 2 attack", "env 2 attack", "env_2_attack" }));
            addTracked ("f_dec",  findExact ({ "envelope 2 decay", "env 2 decay", "env_2_decay" }));
            addTracked ("f_sus",  findExact ({ "envelope 2 sustain", "env 2 sustain", "env_2_sustain" }));
            statusText = hostedPluginName + " — Vital Calibrated v2 (Env 1 + Env 2)";
            return;
        }
    }

    // 3. Surge XT (Scene A + B Amp EG & Filter EG exact 2^(-8+13x) curve)
    if (nmLow.contains ("surge") || findExact ({ "a amp eg attack", "a aeg attack" }) != nullptr)
    {
        auto* aa = findExact ({ "a amp eg attack", "a aeg attack" });
        if (aa != nullptr)
        {
            synthKind = SynthKind::SurgeXT;
            addTracked ("a_aeg_att",   aa);
            addTracked ("a_aeg_shape", findExact ({ "a amp eg attack shape", "a aeg attack shape" }));
            addTracked ("a_aeg_dec",   findExact ({ "a amp eg decay", "a aeg decay" }));
            addTracked ("a_aeg_sus",   findExact ({ "a amp eg sustain", "a aeg sustain" }));
            addTracked ("a_feg_att",   findExact ({ "a filter eg attack", "a feg attack" }));
            addTracked ("a_feg_dec",   findExact ({ "a filter eg decay", "a feg decay" }));
            addTracked ("a_feg_sus",   findExact ({ "a filter eg sustain", "a feg sustain" }));

            addTracked ("b_aeg_att",   findExact ({ "b amp eg attack", "b aeg attack" }));
            addTracked ("b_aeg_shape", findExact ({ "b amp eg attack shape", "b aeg attack shape" }));
            addTracked ("b_aeg_dec",   findExact ({ "b amp eg decay", "b aeg decay" }));
            addTracked ("b_aeg_sus",   findExact ({ "b amp eg sustain", "b aeg sustain" }));
            addTracked ("b_feg_att",   findExact ({ "b filter eg attack", "b feg attack" }));
            addTracked ("b_feg_dec",   findExact ({ "b filter eg decay", "b feg decay" }));
            addTracked ("b_feg_sus",   findExact ({ "b filter eg sustain", "b feg sustain" }));
            statusText = hostedPluginName + " — Surge XT Calibrated v2 (Scene A+B AEG/FEG)";
            return;
        }
    }

    // 4. Generic VST3 auto-discovery
    auto* aAtt = findExact ({ "amp attack", "aeg attack", "amp env attack", "volume attack", "env 1 attack", "envelope 1 attack", "attack" });
    auto* aDec = findExact ({ "amp decay", "aeg decay", "amp env decay", "volume decay", "env 1 decay", "envelope 1 decay", "decay" });
    auto* aSus = findExact ({ "amp sustain", "aeg sustain", "amp env sustain", "volume sustain", "env 1 sustain", "envelope 1 sustain", "sustain" });
    auto* fAtt = findExact ({ "filter attack", "feg attack", "filt env attack", "env 2 attack", "envelope 2 attack" });
    auto* fDec = findExact ({ "filter decay", "feg decay", "env 2 decay", "envelope 2 decay" });
    auto* fSus = findExact ({ "filter sustain", "feg sustain", "env 2 sustain", "envelope 2 sustain" });

    if (aAtt == nullptr)
    {
        for (const auto& e : all)
        {
            if (e.low.contains ("attack") && ! e.low.contains ("filter") && ! e.low.contains ("feg")
                && ! e.low.contains ("pitch") && ! e.low.contains ("lfo") && ! e.low.contains ("mod")
                && ! e.low.contains ("power") && ! e.low.contains ("shape"))
            {
                aAtt = e.param;
                break;
            }
        }
    }
    if (aSus == nullptr)
    {
        for (const auto& e : all)
        {
            if (e.low.contains ("sustain") && ! e.low.contains ("filter") && ! e.low.contains ("feg") && ! e.low.contains ("pedal"))
            {
                aSus = e.param;
                break;
            }
        }
    }
    if (aDec == nullptr)
    {
        for (const auto& e : all)
        {
            if (e.low.contains ("decay") && ! e.low.contains ("filter") && ! e.low.contains ("feg") && ! e.low.contains ("pitch"))
            {
                aDec = e.param;
                break;
            }
        }
    }

    if (aAtt != nullptr)
    {
        synthKind = SynthKind::Generic;
        addTracked ("a_att", aAtt);
        addTracked ("a_dec", aDec);
        addTracked ("a_sus", aSus);
        addTracked ("f_att", fAtt);
        addTracked ("f_dec", fDec);
        addTracked ("f_sus", fSus);
        statusText = hostedPluginName + " — Generic (" + aAtt->getName (64)
                   + (fAtt ? (" + " + fAtt->getName (64)) : "") + ")";
    }
    else
    {
        synthKind = SynthKind::AudioSwellOnly;
        statusText = hostedPluginName + " — Universal Audio Onset-Swell VCA";
    }
}

void AttackOverrideProcessor::pollExternalPresetChange()
{
    if (hostedPlugin == nullptr || tracked.empty())
        return;

    bool extChanged = false;
    if (algParam != nullptr)
    {
        const float av = algParam->getValue();
        if (lastAlgVal >= 0.0f && std::abs (av - lastAlgVal) > 1e-4f)
            extChanged = true;
        lastAlgVal = av;
    }

    for (auto& kv : tracked)
    {
        auto& t = kv.second;
        if (t.param == nullptr) continue;
        const float cur = t.param->getValue();
        if (bypassActive || ! t.hasWritten)
        {
            t.baseVal = cur;
        }
        else if (std::abs (cur - t.lastWritten) > 0.008f)
        {
            // External preset switch inside hosted VST3!
            t.baseVal = cur;
            t.hasWritten = false;
            t.lastWritten = -1.0f;
            extChanged = true;
        }
    }

    if (extChanged && ! bypassActive)
    {
        for (auto& kv : tracked)
        {
            auto& t = kv.second;
            if (t.param != nullptr && t.hasWritten)
            {
                const float c = t.param->getValue();
                if (std::abs (c - t.lastWritten) > 0.002f)
                    t.baseVal = c;
                t.hasWritten = false;
            }
        }
        applyOverride();
    }
}

void AttackOverrideProcessor::applyOverride()
{
    const float raw        = apvts.getRawParameterValue ("attack")->load();
    const bool padAssist   = apvts.getRawParameterValue ("pad_assist")->load() > 0.5f;
    const bool trackFilter = apvts.getRawParameterValue ("track_filter")->load() > 0.5f;
    const int engineMode   = (int) std::lround (apvts.getRawParameterValue ("engine_mode")->load());

    if (raw >= kPresetThresh)
    {
        bypassActive = true;
        audioSwellActive.store (false, std::memory_order_relaxed);
        restoreAllTracked();
        return;
    }

    bypassActive = false;
    const float ms = dialToMs (raw);
    const float filtMs = std::max (kMinMs, ms * 0.6f);

    float padAmt = 0.0f;
    if (padAssist && ms > kPadAssistStartMs)
    {
        padAmt = std::clamp (
            std::log10 (ms / kPadAssistStartMs) / std::log10 (kMaxMs / kPadAssistStartMs),
            0.0f, 1.0f);
    }

    // Decide Audio Swell VCA vs Synth Parameter Override
    const bool forceSwell = (engineMode == 2);
    const bool autoSwell  = (engineMode == 0 && synthKind == SynthKind::AudioSwellOnly);

    if (forceSwell || autoSwell)
    {
        restoreAllTracked();
        audioSwellMs.store (ms, std::memory_order_relaxed);
        audioSwellActive.store (true, std::memory_order_relaxed);
        return;
    }

    audioSwellActive.store (false, std::memory_order_relaxed);

    if (hostedPlugin == nullptr || tracked.empty())
        return;

    if (synthKind == SynthKind::Dexed)
    {
        int dxAlg = 0;
        if (algParam != nullptr)
        {
            const float rawA = algParam->getValue();
            dxAlg = std::clamp ((int) std::lround (rawA * 31.0f), 0, 31);
            lastAlgVal = rawA;
        }
        const float r1Norm = msToDexedRate1Norm (ms);
        const float dxLvlLift = (padAmt > 0.01f) ? std::pow (padAmt, 0.35f) : 0.0f;

        for (int op = 1; op <= 6; ++op)
        {
            const std::string s = std::to_string (op);
            if (isDx7Carrier (dxAlg, op))
            {
                writeTracked ("r1_" + s, r1Norm);
                if (padAmt > 0.01f)
                {
                    writeTracked ("l4_" + s, 0.0f);
                    if (tracked.count ("l1_" + s)) { const float b = tracked["l1_" + s].baseVal; writeTracked ("l1_" + s, b + dxLvlLift * std::max (0.0f, 0.96f - b)); }
                    if (tracked.count ("l2_" + s)) { const float b = tracked["l2_" + s].baseVal; writeTracked ("l2_" + s, b + dxLvlLift * std::max (0.0f, 0.93f - b)); }
                    if (tracked.count ("l3_" + s)) { const float b = tracked["l3_" + s].baseVal; writeTracked ("l3_" + s, b + dxLvlLift * std::max (0.0f, 0.91f - b)); }
                }
                else
                {
                    for (const char* k : { "l1_", "l2_", "l3_", "l4_", "r2_", "r3_" })
                        restoreOne (std::string (k) + s);
                }
            }
            else
            {
                // Modulator intelligence: fast side snaps pads, slow side keeps FM harmonics rich
                if (ms < 35.0f && tracked.count ("r1_" + s) && tracked["r1_" + s].baseVal < r1Norm)
                    writeTracked ("r1_" + s, r1Norm);
                else
                    restoreOne ("r1_" + s);

                if (padAmt > 0.05f)
                {
                    if (tracked.count ("r2_" + s) && tracked["r2_" + s].baseVal > 0.42f)
                    {
                        const float b = tracked["r2_" + s].baseVal;
                        writeTracked ("r2_" + s, b - padAmt * 0.55f * (b - 0.34f));
                    }
                    if (tracked.count ("r3_" + s) && tracked["r3_" + s].baseVal > 0.42f)
                    {
                        const float b = tracked["r3_" + s].baseVal;
                        writeTracked ("r3_" + s, b - padAmt * 0.55f * (b - 0.34f));
                    }
                    if (tracked.count ("l2_" + s) && tracked["l2_" + s].baseVal < 0.80f)
                    {
                        const float b = tracked["l2_" + s].baseVal;
                        writeTracked ("l2_" + s, b + dxLvlLift * 0.45f * (0.80f - b));
                    }
                    if (tracked.count ("l3_" + s) && tracked["l3_" + s].baseVal < 0.80f)
                    {
                        const float b = tracked["l3_" + s].baseVal;
                        writeTracked ("l3_" + s, b + dxLvlLift * 0.45f * (0.80f - b));
                    }
                }
                else
                {
                    for (const char* k : { "r2_", "r3_", "l1_", "l2_", "l3_", "l4_" })
                        restoreOne (std::string (k) + s);
                }
            }
        }
        return;
    }

    if (synthKind == SynthKind::Vital)
    {
        writeTracked ("a_att", msToVitalNorm (ms));
        writeTracked ("a_pow", 0.5f); // linear attack power
        if (padAmt > 0.01f)
        {
            if (tracked.count ("a_sus")) { const float b = tracked["a_sus"].baseVal; writeTracked ("a_sus", b + padAmt * std::max (0.0f, 0.88f - b)); }
            if (tracked.count ("a_dec")) { const float b = tracked["a_dec"].baseVal; writeTracked ("a_dec", b + padAmt * std::max (0.0f, 0.70f - b)); }
            if (tracked.count ("f_sus")) { const float b = tracked["f_sus"].baseVal; writeTracked ("f_sus", b + padAmt * std::max (0.0f, 0.70f - b)); }
            if (tracked.count ("f_dec")) { const float b = tracked["f_dec"].baseVal; writeTracked ("f_dec", b + padAmt * std::max (0.0f, 0.67f - b)); }
        }
        else
        {
            for (const char* k : { "a_sus", "a_dec", "f_sus", "f_dec" }) restoreOne (k);
        }
        if (trackFilter) writeTracked ("f_att", msToVitalNorm (filtMs));
        else             restoreOne ("f_att");
        return;
    }

    if (synthKind == SynthKind::SurgeXT)
    {
        const float sn = msToSurgeNorm (ms);
        const float sfn = msToSurgeNorm (filtMs);
        for (const char* sc : { "a_", "b_" })
        {
            const std::string p (sc);
            writeTracked (p + "aeg_att", sn);
            writeTracked (p + "aeg_shape", 0.5f);
            if (padAmt > 0.01f)
            {
                if (tracked.count (p + "aeg_sus")) { const float b = tracked[p + "aeg_sus"].baseVal; writeTracked (p + "aeg_sus", b + padAmt * std::max (0.0f, 0.88f - b)); }
                if (tracked.count (p + "aeg_dec")) { const float b = tracked[p + "aeg_dec"].baseVal; writeTracked (p + "aeg_dec", b + padAmt * std::max (0.0f, 0.82f - b)); }
                if (tracked.count (p + "feg_sus")) { const float b = tracked[p + "feg_sus"].baseVal; writeTracked (p + "feg_sus", b + padAmt * std::max (0.0f, 0.70f - b)); }
                if (tracked.count (p + "feg_dec")) { const float b = tracked[p + "feg_dec"].baseVal; writeTracked (p + "feg_dec", b + padAmt * std::max (0.0f, 0.80f - b)); }
            }
            else
            {
                for (const char* k : { "aeg_sus", "aeg_dec", "feg_sus", "feg_dec" })
                    restoreOne (p + k);
            }
            if (trackFilter) writeTracked (p + "feg_att", sfn);
            else             restoreOne (p + "feg_att");
        }
        return;
    }

    // Generic subtractive VST3
    writeTracked ("a_att", msToGenericNorm (ms));
    if (padAmt > 0.01f)
    {
        if (tracked.count ("a_sus")) { const float b = tracked["a_sus"].baseVal; writeTracked ("a_sus", b + padAmt * std::max (0.0f, 0.85f - b)); }
        if (tracked.count ("a_dec")) { const float b = tracked["a_dec"].baseVal; writeTracked ("a_dec", b + padAmt * std::max (0.0f, 0.72f - b)); }
        if (tracked.count ("f_sus")) { const float b = tracked["f_sus"].baseVal; writeTracked ("f_sus", b + padAmt * std::max (0.0f, 0.65f - b)); }
        if (tracked.count ("f_dec")) { const float b = tracked["f_dec"].baseVal; writeTracked ("f_dec", b + padAmt * std::max (0.0f, 0.68f - b)); }
    }
    else
    {
        for (const char* k : { "a_sus", "a_dec", "f_sus", "f_dec" }) restoreOne (k);
    }
    if (trackFilter) writeTracked ("f_att", msToGenericNorm (filtMs));
    else             restoreOne ("f_att");
}

void AttackOverrideProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    auto xml = state.createXml();
    if (xml == nullptr) return;

    xml->setAttribute ("hostedPluginPath", hostedPluginPath);
    xml->setAttribute ("hostedPluginName", hostedPluginName);

    if (hostedPlugin != nullptr)
    {
        // Save baseline-restored child state if we're currently overriding so reopening preserves true preset defaults!
        const bool wasOverriding = ! bypassActive;
        if (wasOverriding) restoreAllTracked();

        juce::MemoryBlock childState;
        hostedPlugin->getStateInformation (childState);
        if (childState.getSize() > 0)
            xml->setAttribute ("childStateB64", childState.toBase64Encoding());

        if (wasOverriding) applyOverride();
    }

    copyXmlToBinary (*xml, destData);
}

void AttackOverrideProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return;

    const auto savedPath = xml->getStringAttribute ("hostedPluginPath");
    const auto childB64  = xml->getStringAttribute ("childStateB64");

    apvts.replaceState (juce::ValueTree::fromXml (*xml));

    if (savedPath.isNotEmpty() && juce::File (savedPath).exists())
    {
        juce::String err;
        if (loadChildVST3 (juce::File (savedPath), err))
        {
            if (childB64.isNotEmpty())
            {
                juce::MemoryBlock childState;
                if (childState.fromBase64Encoding (childB64) && hostedPlugin != nullptr)
                {
                    hostedPlugin->setStateInformation (childState.getData(), (int) childState.getSize());
                    detectAndBindChildParams();
                }
            }
            applyOverride();
        }
    }
}

juce::AudioProcessorEditor* AttackOverrideProcessor::createEditor()
{
    return new AttackOverrideEditor (*this);
}

#if ! TN_BUILDING_UNIT_TESTS
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new AttackOverrideProcessor();
}
#endif
