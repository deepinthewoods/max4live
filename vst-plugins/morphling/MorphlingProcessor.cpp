#include "MorphlingProcessor.h"
#include "MorphlingEditor.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
constexpr float kEps = 1e-5f;
}

MorphlingProcessor::MorphlingProcessor()
    : AudioProcessor (
#if MORPHLING_IS_SYNTH
          BusesProperties()
              .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
#else
          BusesProperties()
              .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
              .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
#endif
      ),
      apvts (*this, nullptr, "MorphlingState", createParameterLayout())
{
    // Pure VST3 child hosting only (zero VST2 SDK!)
    formatManager.addFormat (std::make_unique<juce::VST3PluginFormat>());

    for (auto* id : { "morph", "partial", "power_gate", "snap_disc", "child_active" })
        apvts.addParameterListener (id, this);

    startTimerHz (60);
}

MorphlingProcessor::~MorphlingProcessor()
{
    stopTimer();
    for (auto* id : { "morph", "partial", "power_gate", "snap_disc", "child_active" })
        apvts.removeParameterListener (id, this);
    unloadChildVST3();
}

juce::AudioProcessorValueTreeState::ParameterLayout MorphlingProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    params.push_back (std::make_unique<juce::AudioParameterFloat> (
        juce::ParameterID { "morph", 1 }, "Morph",
        juce::NormalisableRange<float> (0.0f, 127.0f, 0.01f), 0.0f));

    params.push_back (std::make_unique<juce::AudioParameterInt> (
        juce::ParameterID { "slot", 1 }, "Slot", 0, 127, 0));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "partial", 1 }, "Partial Mode", false));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "power_gate", 1 }, "Power Gate", true));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "snap_disc", 1 }, "Snap Discrete", true));

    params.push_back (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { "child_active", 1 }, "Child Active", true));

    return { params.begin(), params.end() };
}

bool MorphlingProcessor::shouldExcludeParamName (const juce::String& name)
{
    const auto low = name.trim().toLowerCase();
    if (low.startsWith ("midi cc "))
        return true;
    return low == "program" || low == "program change" || low == "preset"
        || low == "init" || low == "category" || low == "bank";
}

void MorphlingProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = (sampleRate > 1000.0) ? sampleRate : 44100.0;
    currentBlockSize  = (samplesPerBlock > 0) ? samplesPerBlock : 512;

    const juce::SpinLock::ScopedLockType sl (hostLock);
    if (hostedPlugin != nullptr)
    {
        hostedPlugin->setPlayConfigDetails (getTotalNumInputChannels(),
                                            getTotalNumOutputChannels(),
                                            currentSampleRate, currentBlockSize);
        hostedPlugin->prepareToPlay (currentSampleRate, currentBlockSize);
    }
}

void MorphlingProcessor::releaseResources()
{
    const juce::SpinLock::ScopedLockType sl (hostLock);
    if (hostedPlugin != nullptr)
        hostedPlugin->releaseResources();
}

bool MorphlingProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto& out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::stereo() && out != juce::AudioChannelSet::mono())
        return false;
#if ! MORPHLING_IS_SYNTH
    if (layouts.getMainInputChannelSet() != out)
        return false;
#endif
    return true;
}

void MorphlingProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const bool childOn = effectiveChildActive.load (std::memory_order_relaxed);

    const juce::SpinLock::ScopedTryLockType sl (hostLock);
    if (sl.isLocked() && hostedPlugin != nullptr && childOn)
    {
        hostedPlugin->setPlayHead (getPlayHead());
        hostedPlugin->processBlock (buffer, midiMessages);
    }
    else
    {
#if MORPHLING_IS_SYNTH
        // Instrument mode with no child or power-gated off -> silence
        buffer.clear();
#else
        // Audio FX mode with no child or power-gated off -> clean dry passthrough!
        juce::ignoreUnused (buffer);
#endif
    }
}

void MorphlingProcessor::parameterChanged (const juce::String& parameterID, float newValue)
{
    if (parameterID == "child_active")
    {
        effectiveChildActive.store (newValue > 0.5f, std::memory_order_relaxed);
        return;
    }

    if (parameterID == "partial" || parameterID == "power_gate" || parameterID == "snap_disc")
        morphForce.store (true, std::memory_order_relaxed);

    morphDirty.store (true, std::memory_order_release);
}

void MorphlingProcessor::timerCallback()
{
    if (morphDirty.exchange (false, std::memory_order_acq_rel))
    {
        const bool force = morphForce.exchange (false, std::memory_order_acq_rel);
        applyMorph (force);
    }
}

void MorphlingProcessor::unloadChildVST3()
{
    std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
    {
        const juce::SpinLock::ScopedLockType sl (hostLock);
        oldPlugin = std::move (hostedPlugin);
    }
    trackedParams.clear();
    powerParamIdx = -1;
    hostedPluginName.clear();
    hostedPluginPath.clear();
    partialIndices.clear();
    oldPlugin.reset();
    statusText = "No plugin loaded — click Load VST3...";
}

bool MorphlingProcessor::loadChildVST3 (const juce::File& vst3File, juce::String& errorOut)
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

    instance->setPlayConfigDetails (getTotalNumInputChannels(),
                                    getTotalNumOutputChannels(),
                                    currentSampleRate, currentBlockSize);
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

    indexHostedParameters();
    reindexAllSnapshots();
    rebuildUsedSlotsAndGate();
    recomputePartialIndices();

    statusText = hostedPluginName + " (" + juce::String ((int) trackedParams.size()) + " params) — "
               + juce::String (getOccupiedSlotCount()) + " snapshots";

    if (! usedSlots.empty())
        applyMorph (true);

    return true;
}

void MorphlingProcessor::indexHostedParameters()
{
    trackedParams.clear();
    powerParamIdx = -1;
    if (hostedPlugin == nullptr)
        return;

    const auto& params = hostedPlugin->getParameters();
    trackedParams.reserve ((size_t) params.size());

    for (auto* p : params)
    {
        if (p == nullptr) continue;
        const juce::String nm = p->getName (128).trim();
        if (nm.isEmpty() || shouldExcludeParamName (nm)) continue;

        TrackedParam tp;
        tp.param = p;
        tp.name = nm.toStdString();
        tp.isDiscrete = p->isBoolean() || p->isDiscrete() || (p->getNumSteps() > 0 && p->getNumSteps() <= 32);
        tp.lastWritten = p->getValue();

        const auto low = nm.toLowerCase();
        if (powerParamIdx < 0)
        {
            if (low == "device on" || low == "on/off" || low == "active" || low == "power" || low == "enabled")
            {
                tp.isPowerParam = true;
                tp.powerInverted = false;
                powerParamIdx = (int) trackedParams.size();
            }
            else if (low == "bypass")
            {
                tp.isPowerParam = true;
                tp.powerInverted = true;
                powerParamIdx = (int) trackedParams.size();
            }
        }

        trackedParams.push_back (std::move (tp));
    }
}

void MorphlingProcessor::reindexAllSnapshots()
{
    const size_t N = trackedParams.size();
    for (auto& s : slots)
    {
        if (! s.used) continue;
        s.arr.assign (N, std::numeric_limits<float>::quiet_NaN());
        for (size_t i = 0; i < N; ++i)
        {
            auto it = s.byName.find (trackedParams[i].name);
            if (it != s.byName.end())
                s.arr[i] = it->second;
        }
    }
}

bool MorphlingProcessor::isSlotOccupied (int slotIdx) const
{
    return slotIdx >= 0 && slotIdx < kMaxSlots && slots[(size_t) slotIdx].used;
}

bool MorphlingProcessor::isSlotPowered (int slotIdx) const
{
    if (! isSlotOccupied (slotIdx))
        return false;
    const auto& s = slots[(size_t) slotIdx];
    if (! s.childActive)
        return false;
    if (powerParamIdx >= 0 && (size_t) powerParamIdx < s.arr.size())
    {
        const float pv = s.arr[(size_t) powerParamIdx];
        if (std::isfinite (pv))
        {
            const bool inv = trackedParams[(size_t) powerParamIdx].powerInverted;
            return inv ? (pv < 0.5f) : (pv > 0.5f);
        }
    }
    return true;
}

int MorphlingProcessor::getOccupiedSlotCount() const
{
    return (int) usedSlots.size();
}

MorphlingProcessor::SlotMapView MorphlingProcessor::getSlotMapView() const
{
    SlotMapView v;
    for (int i = 0; i < kMaxSlots; ++i)
    {
        if (! slots[(size_t) i].used) v.state[(size_t) i] = 0;
        else v.state[(size_t) i] = isSlotPowered (i) ? 1 : 2;
    }
    return v;
}

void MorphlingProcessor::rebuildUsedSlotsAndGate()
{
    usedSlots.clear();
    for (int i = 0; i < kMaxSlots; ++i)
        if (slots[(size_t) i].used)
            usedSlots.push_back (i);

    // Exact morpher.js recomputePowerGate()
    int F = -1;
    int L = -1;
    for (int idx : usedSlots)
    {
        if (isSlotPowered (idx))
        {
            F = idx;
            break;
        }
    }
    if (F >= 0)
    {
        for (int idx : usedSlots)
        {
            if (idx >= F) break;
            if (! isSlotPowered (idx)) L = idx;
        }
    }
    gateFirstOn = F;
    gateLastOff = L;
    gateThreshold = (F < 0) ? 999.0f : (float) (L + 1);
}

void MorphlingProcessor::recomputePartialIndices()
{
    partialIndices.clear();
    const size_t N = trackedParams.size();
    if (N == 0 || usedSlots.size() <= 1)
        return;

    for (size_t i = 0; i < N; ++i)
    {
        bool have = false;
        float firstVal = 0.0f;
        bool changed = false;
        for (int sIdx : usedSlots)
        {
            const auto& arr = slots[(size_t) sIdx].arr;
            if (i >= arr.size() || ! std::isfinite (arr[i])) continue;
            if (! have) { firstVal = arr[i]; have = true; }
            else if (std::abs (arr[i] - firstVal) > kEps) { changed = true; break; }
        }
        if (changed)
            partialIndices.push_back ((int) i);
    }

    if (powerParamIdx >= 0 && std::find (partialIndices.begin(), partialIndices.end(), powerParamIdx) == partialIndices.end())
        partialIndices.push_back (powerParamIdx);
}

bool MorphlingProcessor::captureSlot (int slotIdx)
{
    if (slotIdx < 0 || slotIdx >= kMaxSlots)
        return false;

    auto& snap = slots[(size_t) slotIdx];
    snap.used = true;
    snap.childActive = apvts.getRawParameterValue ("child_active")->load() > 0.5f;
    snap.byName.clear();
    snap.arr.resize (trackedParams.size(), std::numeric_limits<float>::quiet_NaN());

    if (hostedPlugin != nullptr)
    {
        for (size_t i = 0; i < trackedParams.size(); ++i)
        {
            const float v = trackedParams[i].param->getValue();
            snap.arr[i] = v;
            snap.byName[trackedParams[i].name] = v;
        }
    }

    rebuildUsedSlotsAndGate();
    recomputePartialIndices();

    statusText = "Captured Slot " + juce::String (slotIdx)
               + (snap.childActive ? "" : " [OFF]")
               + " (" + juce::String (getOccupiedSlotCount()) + " snapshots, "
               + juce::String ((int) partialIndices.size()) + " changing params)";
    return true;
}

void MorphlingProcessor::clearSlot (int slotIdx)
{
    if (slotIdx < 0 || slotIdx >= kMaxSlots) return;
    slots[(size_t) slotIdx] = Snapshot {};
    rebuildUsedSlotsAndGate();
    recomputePartialIndices();
    statusText = "Cleared Slot " + juce::String (slotIdx) + " (" + juce::String (getOccupiedSlotCount()) + " snapshots left)";
}

void MorphlingProcessor::clearAllSlots()
{
    for (auto& s : slots) s = Snapshot {};
    usedSlots.clear();
    partialIndices.clear();
    gateFirstOn = -1;
    gateLastOff = -1;
    gateThreshold = 999.0f;
    statusText = "Cleared all 128 snapshots";
}

void MorphlingProcessor::recallSlot (int slotIdx)
{
    slotIdx = std::clamp (slotIdx, 0, kMaxSlots - 1);
    if (auto* p = apvts.getParameter ("morph"))
        p->setValueNotifyingHost (p->convertTo0to1 ((float) slotIdx));
    applyMorph (true);
}

void MorphlingProcessor::applyMorph (bool forceWrite)
{
    if (usedSlots.empty())
        return;

    const float rawMorph   = apvts.getRawParameterValue ("morph")->load();
    const bool partialOn   = apvts.getRawParameterValue ("partial")->load() > 0.5f;
    const bool powerGateOn = apvts.getRawParameterValue ("power_gate")->load() > 0.5f;
    const bool snapDisc    = apvts.getRawParameterValue ("snap_disc")->load() > 0.5f;

    float pos = std::clamp (rawMorph, 0.0f, 127.0f);
    bool childOnOverride = true;
    bool hasPowerOverride = false;

    if (powerGateOn)
    {
        if (gateFirstOn < 0)
        {
            childOnOverride = false;
            hasPowerOverride = true;
        }
        else if (gateLastOff >= 0)
        {
            hasPowerOverride = true;
            if (pos < gateThreshold)
            {
                childOnOverride = false;
            }
            else
            {
                childOnOverride = true;
                const float denom = 127.0f - gateThreshold;
                if (denom > 1e-4f)
                    pos = std::clamp ((float) gateLastOff + (pos - gateThreshold) * ((127.0f - (float) gateLastOff) / denom), 0.0f, 127.0f);
            }
        }
        else
        {
            childOnOverride = true;
            hasPowerOverride = true;
        }
        effectiveChildActive.store (childOnOverride, std::memory_order_relaxed);
    }

    // Binary search nearest neighbors in usedSlots (exact morpher.js neighborsOf)
    auto it = std::lower_bound (usedSlots.begin(), usedSlots.end(), (int) std::ceil (pos));
    int Ri = (it != usedSlots.end()) ? *it : -1;
    int Li = (it != usedSlots.begin()) ? *(it - 1) : -1;

    // Exact hit on a slot
    auto exactIt = std::lower_bound (usedSlots.begin(), usedSlots.end(), (int) std::floor (pos));
    if (exactIt != usedSlots.end() && std::abs ((float) (*exactIt) - pos) < 1e-4f)
        Li = Ri = *exactIt;

    if (Li < 0 && Ri < 0) return;

    const int leftSlot  = (Li >= 0) ? Li : Ri;
    const int rightSlot = (Ri >= 0) ? Ri : Li;
    const float segt = (leftSlot == rightSlot)
                           ? 0.0f
                           : std::clamp ((pos - (float) leftSlot) / (float) (rightSlot - leftSlot), 0.0f, 1.0f);

    if (hostedPlugin != nullptr && ! trackedParams.empty())
    {
        const auto& arrA = slots[(size_t) leftSlot].arr;
        const auto& arrB = slots[(size_t) rightSlot].arr;
        const bool usePartial = partialOn && ! partialIndices.empty();

        auto writeOne = [&] (size_t idx) {
            if (idx >= trackedParams.size()) return;
            auto& tp = trackedParams[idx];
            const float a = (idx < arrA.size()) ? arrA[idx] : std::numeric_limits<float>::quiet_NaN();
            const float b = (idx < arrB.size()) ? arrB[idx] : std::numeric_limits<float>::quiet_NaN();

            float val = std::numeric_limits<float>::quiet_NaN();
            if (std::isfinite (a) && std::isfinite (b))
            {
                if (snapDisc && tp.isDiscrete) val = (segt < 0.5f) ? a : b;
                else val = a + (b - a) * segt;
            }
            else if (std::isfinite (a)) val = a;
            else if (std::isfinite (b)) val = b;

            if (hasPowerOverride && (int) idx == powerParamIdx)
                val = tp.powerInverted ? (childOnOverride ? 0.0f : 1.0f)
                                       : (childOnOverride ? 1.0f : 0.0f);

            if (! std::isfinite (val)) return;
            val = std::clamp (val, 0.0f, 1.0f);

            if (forceWrite || std::abs (tp.lastWritten - val) > kEps)
            {
                tp.param->setValue (val);
                tp.lastWritten = val;
            }
        };

        if (usePartial)
        {
            for (int idx : partialIndices)
                writeOne ((size_t) idx);
        }
        else
        {
            for (size_t i = 0; i < trackedParams.size(); ++i)
                writeOne (i);
        }
    }

    if (powerGateOn && ! effectiveChildActive.load (std::memory_order_relaxed))
    {
        statusText = "Power Gate: BYPASSED (Morph " + juce::String (rawMorph, 1)
                   + " < " + juce::String (gateThreshold, 0) + ")";
    }
    else if (leftSlot == rightSlot)
    {
        statusText = hostedPluginName + " — At Slot " + juce::String (leftSlot)
                   + " (" + juce::String (getOccupiedSlotCount()) + " snapshots)";
    }
    else
    {
        statusText = hostedPluginName + " — Slot " + juce::String (leftSlot)
                   + " -> Slot " + juce::String (rightSlot)
                   + " (" + juce::String ((int) std::lround (segt * 100.0f)) + "%)";
    }
}

bool MorphlingProcessor::exportSnapshotsJson (const juce::File& file, juce::String& errOut) const
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("format", "tn_morphling_v1");
    root->setProperty ("pluginName", hostedPluginName);
    root->setProperty ("pluginPath", hostedPluginPath);

    auto* slotsObj = new juce::DynamicObject();
    for (int i = 0; i < kMaxSlots; ++i)
    {
        if (! slots[(size_t) i].used) continue;
        auto* sObj = new juce::DynamicObject();
        sObj->setProperty ("childActive", slots[(size_t) i].childActive);
        auto* pObj = new juce::DynamicObject();
        for (const auto& kv : slots[(size_t) i].byName)
            pObj->setProperty (juce::String (kv.first), (double) kv.second);
        sObj->setProperty ("params", juce::var (pObj));
        slotsObj->setProperty (juce::String (i), juce::var (sObj));
    }
    root->setProperty ("slots", juce::var (slotsObj));

    const auto text = juce::JSON::toString (juce::var (root), false);
    if (! file.replaceWithText (text))
    {
        errOut = "Could not write " + file.getFullPathName();
        return false;
    }
    return true;
}

bool MorphlingProcessor::importSnapshotsJson (const juce::File& file, juce::String& errOut)
{
    const auto parsed = juce::JSON::parse (file);
    auto* root = parsed.getDynamicObject();
    if (root == nullptr)
    {
        errOut = "Invalid Morphling JSON file";
        return false;
    }
    auto* slotsObj = root->getProperty ("slots").getDynamicObject();
    if (slotsObj == nullptr)
    {
        errOut = "JSON missing 'slots' object";
        return false;
    }

    clearAllSlots();
    int loaded = 0;
    for (const auto& prop : slotsObj->getProperties())
    {
        const int idx = prop.name.toString().getIntValue();
        if (idx < 0 || idx >= kMaxSlots) continue;
        auto* sObj = prop.value.getDynamicObject();
        if (sObj == nullptr) continue;

        auto& snap = slots[(size_t) idx];
        snap.used = true;
        snap.childActive = sObj->hasProperty ("childActive") ? (bool) sObj->getProperty ("childActive") : true;
        snap.byName.clear();
        if (auto* pObj = sObj->getProperty ("params").getDynamicObject())
        {
            for (const auto& kv : pObj->getProperties())
                snap.byName[kv.name.toString().toStdString()] = (float) (double) kv.value;
        }
        loaded++;
    }

    reindexAllSnapshots();
    rebuildUsedSlotsAndGate();
    recomputePartialIndices();
    applyMorph (true);
    statusText = "Imported " + juce::String (loaded) + " snapshots from " + file.getFileName();
    return true;
}

void MorphlingProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    auto xml = state.createXml();
    if (xml == nullptr) return;

    xml->setAttribute ("hostedPluginPath", hostedPluginPath);
    xml->setAttribute ("hostedPluginName", hostedPluginName);

    if (hostedPlugin != nullptr)
    {
        juce::MemoryBlock childState;
        hostedPlugin->getStateInformation (childState);
        if (childState.getSize() > 0)
            xml->setAttribute ("childStateB64", childState.toBase64Encoding());
    }

    auto* snapsXml = xml->createNewChildElement ("Snapshots");
    for (int i = 0; i < kMaxSlots; ++i)
    {
        if (! slots[(size_t) i].used) continue;
        auto* sEl = snapsXml->createNewChildElement ("Slot");
        sEl->setAttribute ("idx", i);
        sEl->setAttribute ("active", slots[(size_t) i].childActive ? 1 : 0);
        for (const auto& kv : slots[(size_t) i].byName)
        {
            auto* pEl = sEl->createNewChildElement ("P");
            pEl->setAttribute ("n", juce::String (kv.first));
            pEl->setAttribute ("v", (double) kv.second);
        }
    }

    copyXmlToBinary (*xml, destData);
}

void MorphlingProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return;

    const auto savedPath = xml->getStringAttribute ("hostedPluginPath");
    const auto childB64  = xml->getStringAttribute ("childStateB64");

    // Extract snapshots before replacing APVTS state
    std::array<Snapshot, kMaxSlots> restoredSlots;
    if (auto* snapsXml = xml->getChildByName ("Snapshots"))
    {
        for (auto* sEl : snapsXml->getChildWithTagNameIterator ("Slot"))
        {
            const int idx = sEl->getIntAttribute ("idx", -1);
            if (idx < 0 || idx >= kMaxSlots) continue;
            auto& snap = restoredSlots[(size_t) idx];
            snap.used = true;
            snap.childActive = sEl->getIntAttribute ("active", 1) != 0;
            for (auto* pEl : sEl->getChildWithTagNameIterator ("P"))
                snap.byName[pEl->getStringAttribute ("n").toStdString()] = (float) pEl->getDoubleAttribute ("v", 0.0);
        }
        xml->removeChildElement (snapsXml, true);
    }

    apvts.replaceState (juce::ValueTree::fromXml (*xml));

    slots = std::move (restoredSlots);

    if (savedPath.isNotEmpty() && juce::File (savedPath).exists())
    {
        juce::String err;
        if (loadChildVST3 (juce::File (savedPath), err) && childB64.isNotEmpty())
        {
            juce::MemoryBlock childState;
            if (childState.fromBase64Encoding (childB64) && hostedPlugin != nullptr)
                hostedPlugin->setStateInformation (childState.getData(), (int) childState.getSize());
        }
    }

    reindexAllSnapshots();
    rebuildUsedSlotsAndGate();
    recomputePartialIndices();
    morphForce.store (true, std::memory_order_relaxed);
    morphDirty.store (true, std::memory_order_release);
}

juce::AudioProcessorEditor* MorphlingProcessor::createEditor()
{
    return new MorphlingEditor (*this);
}

#if ! TN_BUILDING_UNIT_TESTS
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new MorphlingProcessor();
}
#endif
