#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_core/juce_core.h>
#include <cstring>

namespace tonemap {

/** Pure-VST3 lossless preset state injector for child JUCE-hosted VST3 plugins (zero VST2 SDK!).
 *
 * Supports:
 *  - Vital.vst3 (.vital JSON or .fxp FPCh wrapper -> VstW/CcnK/FBCh inside VC2! <IComponent>)
 *  - Surge XT.vst3 (.fxp -> native 'sub3' chunk inside VC2! <IComponent>)
 *  - UJAM VST3s (.fxb FBCh merged JSON or raw .patch JSON merged onto baseline <IComponent>)
 *  - Standard Steinberg .vstpreset ('VST3' chunk list -> 'Comp' chunk into <IComponent>)
 */
class Vst3PresetLoader
{
public:
    void captureBaseline (juce::AudioPluginInstance& plugin)
    {
        baseXml.reset();
        baseIComponent.reset();
        plugin.getStateInformation (baseRawState);
        baseXml = juce::AudioProcessor::getXmlFromBinary (baseRawState.getData(), (int) baseRawState.getSize());
        if (baseXml != nullptr)
        {
            if (auto* comp = baseXml->getChildByName ("IComponent"))
                baseIComponent.fromBase64Encoding (comp->getAllSubText().trim());
        }
    }

    void clear()
    {
        baseRawState.reset();
        baseXml.reset();
        baseIComponent.reset();
    }

    bool hasBaseline() const { return baseXml != nullptr && baseIComponent.getSize() > 0; }

    bool applyPresetFile (juce::AudioPluginInstance& plugin,
                          const juce::String& synthName,
                          const juce::String& recallMode,
                          const juce::File& presetFile) const
    {
        if (! hasBaseline() || ! presetFile.existsAsFile())
            return false;

        juce::MemoryBlock fileData;
        if (! presetFile.loadFileAsData (fileData) || fileData.getSize() < 16)
            return false;

        const auto lowSynth = synthName.toLowerCase();
        const auto ext      = presetFile.getFileExtension().toLowerCase();
        juce::MemoryBlock newIComp;

        if (ext == ".vstpreset")
        {
            if (! extractVstPresetComp (fileData, newIComp))
                return false;
        }
        else if (recallMode == "vital_host" || lowSynth.contains ("vital") || ext == ".vital")
        {
            if (! buildVitalIComponent (fileData, newIComp))
                return false;
        }
        else if (recallMode == "surge_osc" || lowSynth.contains ("surge"))
        {
            if (! extractSurgeSub3 (fileData, newIComp))
                return false;
        }
        else if (recallMode == "ujam_host" || ext == ".fxb" || ext == ".patch")
        {
            if (! buildUjamIComponent (fileData, ext == ".patch", newIComp))
                return false;
        }
        else
        {
            return false;
        }

        return injectIComponent (plugin, newIComp);
    }

private:
    static uint32_t readBE32 (const uint8_t* p)
    {
        return (uint32_t (p[0]) << 24) | (uint32_t (p[1]) << 16) | (uint32_t (p[2]) << 8) | uint32_t (p[3]);
    }

    static void writeBE32 (uint8_t* p, uint32_t v)
    {
        p[0] = uint8_t ((v >> 24) & 0xff);
        p[1] = uint8_t ((v >> 16) & 0xff);
        p[2] = uint8_t ((v >> 8) & 0xff);
        p[3] = uint8_t (v & 0xff);
    }

    static int64_t readLE64 (const uint8_t* p)
    {
        uint64_t v = 0;
        for (int i = 7; i >= 0; --i) v = (v << 8) | uint64_t (p[i]);
        return (int64_t) v;
    }

    static int32_t readLE32 (const uint8_t* p)
    {
        return int32_t (uint32_t (p[0]) | (uint32_t (p[1]) << 8) | (uint32_t (p[2]) << 16) | (uint32_t (p[3]) << 24));
    }

    // Vital: strip optional 60-byte FPCh .fxp header to get raw .vital JSON, wrap in base VstW/CcnK/FBCh (176B)
    bool buildVitalIComponent (const juce::MemoryBlock& fileData, juce::MemoryBlock& out) const
    {
        if (baseIComponent.getSize() < 176)
            return false;
        const auto* bh = static_cast<const uint8_t*> (baseIComponent.getData());
        if (std::memcmp (bh, "VstW", 4) != 0 || std::memcmp (bh + 16, "CcnK", 4) != 0 || std::memcmp (bh + 24, "FBCh", 4) != 0)
            return false;

        const auto* src = static_cast<const uint8_t*> (fileData.getData());
        size_t payloadOffset = 0;
        size_t payloadLen = fileData.getSize();
        if (payloadLen > 60 && std::memcmp (src, "CcnK", 4) == 0 && std::memcmp (src + 8, "FPCh", 4) == 0)
        {
            uint32_t csz = readBE32 (src + 56);
            if (60u + csz <= payloadLen)
            {
                payloadOffset = 60;
                payloadLen = csz;
            }
        }

        out.setSize (176 + payloadLen, false);
        auto* dst = static_cast<uint8_t*> (out.getData());
        std::memcpy (dst, bh, 176);
        std::memcpy (dst + 176, src + payloadOffset, payloadLen);
        writeBE32 (dst + 172, (uint32_t) payloadLen);
        writeBE32 (dst + 20,  (uint32_t) (out.getSize() - 24));
        return true;
    }

    // Surge XT: .fxp contains the exact native 'sub3' IComponent chunk starting at "sub3" (typically offset 60)
    static bool extractSurgeSub3 (const juce::MemoryBlock& fileData, juce::MemoryBlock& out)
    {
        const auto* src = static_cast<const uint8_t*> (fileData.getData());
        const size_t len = fileData.getSize();
        for (size_t i = 0; i + 4 <= std::min (len, (size_t) 256); ++i)
        {
            if (std::memcmp (src + i, "sub3", 4) == 0)
            {
                out.replaceAll (src + i, len - i);
                return true;
            }
        }
        return false;
    }

    // UJAM: .fxb has 160-byte FBCh header + complete merged JSON; .patch merges onto baseIComponent JSON
    bool buildUjamIComponent (const juce::MemoryBlock& fileData, bool isRawPatch, juce::MemoryBlock& out) const
    {
        const auto* src = static_cast<const uint8_t*> (fileData.getData());
        const size_t len = fileData.getSize();

        if (! isRawPatch && len > 164 && std::memcmp (src, "CcnK", 4) == 0 && std::memcmp (src + 8, "FBCh", 4) == 0)
        {
            uint32_t csz = readBE32 (src + 156);
            size_t actualLen = std::min ((size_t) csz, len - 160);
            // Trim trailing NULs if any
            while (actualLen > 0 && src[160 + actualLen - 1] == 0)
                --actualLen;
            out.replaceAll (src + 160, actualLen);
            return actualLen > 2;
        }

        // Raw UJAM .patch JSON -> merge onto baseIComponent JSON by dsp_settings "key"
        auto baseStr = juce::String::fromUTF8 (static_cast<const char*> (baseIComponent.getData()), (int) baseIComponent.getSize());
        auto patchStr = juce::String::fromUTF8 (reinterpret_cast<const char*> (src), (int) len);
        auto baseVar = juce::JSON::parse (baseStr);
        auto patchVar = juce::JSON::parse (patchStr);
        auto* bObj = baseVar.getDynamicObject();
        auto* pObj = patchVar.getDynamicObject();
        if (bObj == nullptr || pObj == nullptr)
            return false;

        for (const char* k : { "general_program_information", "meta", "stateInfos", "uiStates" })
            if (pObj->hasProperty (k))
                bObj->setProperty (k, pObj->getProperty (k));

        if (auto* bDsp = bObj->getProperty ("dsp_settings").getArray())
        {
            if (auto* pDsp = pObj->getProperty ("dsp_settings").getArray())
            {
                std::unordered_map<std::string, juce::DynamicObject*> byKey;
                for (const auto& item : *pDsp)
                    if (auto* o = item.getDynamicObject())
                        if (o->hasProperty ("key"))
                            byKey[o->getProperty ("key").toString().toStdString()] = o;

                for (const auto& item : *bDsp)
                {
                    if (auto* o = item.getDynamicObject())
                    {
                        auto it = byKey.find (o->getProperty ("key").toString().toStdString());
                        if (it != byKey.end())
                        {
                            if (it->second->hasProperty ("value"))
                                o->setProperty ("value", it->second->getProperty ("value"));
                            if (it->second->hasProperty ("valueName"))
                                o->setProperty ("valueName", it->second->getProperty ("valueName"));
                        }
                    }
                }
            }
        }

        auto merged = juce::JSON::toString (baseVar, true);
        auto utf8 = merged.toRawUTF8();
        out.replaceAll (utf8, std::strlen (utf8));
        return out.getSize() > 2;
    }

    // Steinberg .vstpreset ('VST3' header + chunk list containing 'Comp')
    static bool extractVstPresetComp (const juce::MemoryBlock& fileData, juce::MemoryBlock& out)
    {
        const auto* src = static_cast<const uint8_t*> (fileData.getData());
        const size_t len = fileData.getSize();
        if (len < 48 || std::memcmp (src, "VST3", 4) != 0)
            return false;
        int64_t listOff = readLE64 (src + 40);
        if (listOff < 48 || (size_t) listOff + 8 > len)
            return false;
        if (std::memcmp (src + listOff, "List", 4) != 0)
            return false;
        int32_t count = readLE32 (src + listOff + 4);
        size_t pos = (size_t) listOff + 8;
        for (int32_t i = 0; i < count && pos + 20 <= len; ++i)
        {
            if (std::memcmp (src + pos, "Comp", 4) == 0)
            {
                int64_t cOff = readLE64 (src + pos + 4);
                int64_t cSz  = readLE64 (src + pos + 12);
                if (cOff >= 0 && cSz > 0 && (size_t) (cOff + cSz) <= len)
                {
                    out.replaceAll (src + cOff, (size_t) cSz);
                    return true;
                }
            }
            pos += 20;
        }
        return false;
    }

    bool injectIComponent (juce::AudioPluginInstance& plugin, const juce::MemoryBlock& newIComp) const
    {
        auto xmlCopy = std::make_unique<juce::XmlElement> (*baseXml);
        auto b64 = newIComp.toBase64Encoding();
        if (auto* comp = xmlCopy->getChildByName ("IComponent"))
        {
            comp->deleteAllChildElements();
            comp->addTextElement (b64);
        }
        if (auto* ctrl = xmlCopy->getChildByName ("IEditController"))
        {
            // Keep controller in sync if baseline controller matched component size (Vital/UJAM)
            juce::MemoryBlock oldCtrl;
            oldCtrl.fromBase64Encoding (ctrl->getAllSubText().trim());
            if (oldCtrl.getSize() == baseIComponent.getSize())
            {
                ctrl->deleteAllChildElements();
                ctrl->addTextElement (b64);
            }
        }
        juce::MemoryBlock newState;
        juce::AudioProcessor::copyXmlToBinary (*xmlCopy, newState);
        plugin.setStateInformation (newState.getData(), (int) newState.getSize());
        return true;
    }

    juce::MemoryBlock baseRawState;
    std::unique_ptr<juce::XmlElement> baseXml;
    juce::MemoryBlock baseIComponent;
};

} // namespace tonemap
