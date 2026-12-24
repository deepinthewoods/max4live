#pragma once
#include <juce_core/juce_core.h>
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace tonemap {

struct ModeData {
    juce::String key;
    juce::String label;
    int dims = 4; // 4 or 2
    std::array<juce::String, 4> axes { "D1", "D2", "D3", "D4" };
    // Flat coordinates: size == presetCount * dims
    std::vector<float> coords;
};

struct PresetEntry {
    juce::String name;
    juce::String category;
    juce::String path;         // for file/OSC recall (Surge XT, Vital, UJAM)
    std::vector<float> values; // normalized or scaled param values
    std::string vhex;          // optional compact 2-hex-char/param encoding (Dexed 30k)
};

struct QueryResult {
    bool valid = false;
    int anchorIdx = -1;
    bool isMorph = false;
    std::vector<int> indices;
    std::vector<float> weights;
    juce::String statusText;
};

class ToneMapBank {
public:
    juce::String bankFileName;
    juce::String className;
    juce::String deviceNameMatch;
    juce::String recallMode { "params" }; // "params" | "surge_osc" | "vital_host" | "ujam_host"
    juce::String ujamInstrument;

    std::vector<juce::String> paramNames;
    std::vector<bool> discreteMask;
    std::vector<float> paramScales;
    std::vector<int> discreteIndices;
    std::vector<int> primaryTopoIndices;
    std::vector<PresetEntry> presets;
    std::array<ModeData, 6> modes; // 0:umap4d, 1:musical4d, 2:hybrid2p2, 3:attsus, 4:umap2d, 5:musical2d
    std::array<bool, 6> hasMode { false, false, false, false, false, false };

    static inline const std::array<const char*, 6> kModeKeys {
        "umap4d", "musical4d", "hybrid2p2", "attsus", "umap2d", "musical2d"
    };

    bool loadFromFile (const juce::File& file, juce::String& errorOut)
    {
        if (! file.existsAsFile())
        {
            errorOut = "File not found: " + file.getFullPathName();
            return false;
        }
        auto text = file.loadFileAsString();
        auto parsed = juce::JSON::parse (text);
        auto* root = parsed.getDynamicObject();
        if (root == nullptr)
        {
            errorOut = "Invalid JSON in " + file.getFileName();
            return false;
        }

        clear();
        bankFileName    = file.getFileName();
        className       = root->getProperty ("class_name").toString();
        deviceNameMatch = root->getProperty ("device_name_match").toString();
        recallMode      = root->getProperty ("recall_mode").toString();
        if (recallMode.isEmpty()) recallMode = "params";
        ujamInstrument  = root->getProperty ("ujam_instrument").toString();

        // Parameter metadata
        if (auto* pArr = root->getProperty ("param_names").getArray())
        {
            paramNames.reserve ((size_t) pArr->size());
            for (const auto& v : *pArr)
                paramNames.push_back (v.toString());
        }
        if (auto* dArr = root->getProperty ("discrete").getArray())
        {
            discreteMask.reserve ((size_t) dArr->size());
            for (const auto& v : *dArr)
                discreteMask.push_back ((bool) v);
        }
        if (auto* sArr = root->getProperty ("param_scales").getArray())
        {
            paramScales.reserve ((size_t) sArr->size());
            for (const auto& v : *sArr)
                paramScales.push_back ((float) (double) v);
        }

        // Index discrete & primary structural topology params (synth-agnostic!)
        static const juce::StringArray kPrimaryKeys {
            "algorithm", "osc1 shape", "osc2 shape", "filter type",
            "osc2 ring modulation", "osc2 sync"
        };
        for (size_t i = 0; i < paramNames.size(); ++i)
        {
            if (i < discreteMask.size() && discreteMask[i])
                discreteIndices.push_back ((int) i);
            auto low = paramNames[i].toLowerCase();
            if (kPrimaryKeys.contains (low))
                primaryTopoIndices.push_back ((int) i);
        }

        // Presets
        auto* prArr = root->getProperty ("presets").getArray();
        if (prArr == nullptr || prArr->isEmpty())
        {
            errorOut = "Bank has no presets";
            return false;
        }
        presets.reserve ((size_t) prArr->size());
        for (const auto& item : *prArr)
        {
            auto* obj = item.getDynamicObject();
            if (obj == nullptr) continue;
            PresetEntry pe;
            pe.name     = obj->getProperty ("name").toString();
            pe.category = obj->getProperty ("category").toString();
            pe.path     = obj->getProperty ("path").toString();
            if (obj->hasProperty ("vhex"))
            {
                pe.vhex = obj->getProperty ("vhex").toString().toStdString();
            }
            else if (auto* vArr = obj->getProperty ("values").getArray())
            {
                pe.values.reserve ((size_t) vArr->size());
                for (const auto& fv : *vArr)
                    pe.values.push_back ((float) (double) fv);
            }
            presets.push_back (std::move (pe));
        }

        // Modes (4D + 2D)
        auto* modesObj = root->getProperty ("modes").getDynamicObject();
        if (modesObj == nullptr)
        {
            errorOut = "Bank has no modes object";
            return false;
        }
        for (size_t mi = 0; mi < kModeKeys.size(); ++mi)
        {
            auto mVar = modesObj->getProperty (kModeKeys[mi]);
            auto* mObj = mVar.getDynamicObject();
            if (mObj == nullptr) continue;
            auto* cArr = mObj->getProperty ("coords").getArray();
            if (cArr == nullptr || cArr->size() != (int) presets.size()) continue;

            ModeData md;
            md.key   = kModeKeys[mi];
            md.label = mObj->getProperty ("label").toString();
            int dims = (int) mObj->getProperty ("dims");
            if (dims != 2 && dims != 4)
            {
                auto* firstRow = (*cArr)[0].getArray();
                dims = (firstRow != nullptr && firstRow->size() == 2) ? 2 : 4;
            }
            md.dims = dims;
            if (auto* axArr = mObj->getProperty ("axes").getArray())
            {
                for (int a = 0; a < std::min (4, axArr->size()); ++a)
                    md.axes[(size_t) a] = (*axArr)[a].toString();
            }
            md.coords.reserve ((size_t) presets.size() * (size_t) dims);
            for (const auto& rowVar : *cArr)
            {
                auto* row = rowVar.getArray();
                for (int d = 0; d < dims; ++d)
                    md.coords.push_back (row != nullptr && d < row->size() ? (float) (double) (*row)[d] : 0.5f);
            }
            modes[mi] = std::move (md);
            hasMode[mi] = true;
        }

        return ! presets.empty();
    }

    void clear()
    {
        bankFileName.clear();
        className.clear();
        deviceNameMatch.clear();
        recallMode = "params";
        ujamInstrument.clear();
        paramNames.clear();
        discreteMask.clear();
        paramScales.clear();
        discreteIndices.clear();
        primaryTopoIndices.clear();
        presets.clear();
        hasMode.fill (false);
    }

    float getNormalizedParamValue (int presetIdx, int paramIdx) const
    {
        if (presetIdx < 0 || presetIdx >= (int) presets.size()) return 0.0f;
        const auto& p = presets[(size_t) presetIdx];
        float raw = 0.0f;
        if (! p.vhex.empty())
        {
            const size_t pos = (size_t) paramIdx * 2;
            if (pos + 1 < p.vhex.size())
            {
                auto hexNib = [] (char c) -> int {
                    if (c >= '0' && c <= '9') return c - '0';
                    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
                    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
                    return 0;
                };
                raw = (float) ((hexNib (p.vhex[pos]) << 4) | hexNib (p.vhex[pos + 1]));
            }
        }
        else if (paramIdx >= 0 && paramIdx < (int) p.values.size())
        {
            raw = p.values[(size_t) paramIdx];
        }
        float sc = (paramIdx >= 0 && paramIdx < (int) paramScales.size() && paramScales[(size_t) paramIdx] > 0.0f)
                       ? paramScales[(size_t) paramIdx]
                       : 1.0f;
        return sc != 1.0f ? (raw / sc) : raw;
    }

    // Query nearest preset (snap) or Topology-Aware Discrete-Compatibility-Weighted IDW morph (v2!)
    QueryResult query (int modeIdx, std::array<float, 4> q, int prevPresetIdx,
                       bool interpOn, bool snapDiscrete, bool force) const
    {
        QueryResult res;
        if (presets.empty()) return res;
        int mi = juce::jlimit (0, 5, modeIdx);
        if (! hasMode[(size_t) mi])
        {
            for (int f = 0; f < 6; ++f)
                if (hasMode[(size_t) f]) { mi = f; break; }
            if (! hasMode[(size_t) mi]) return res;
        }

        const auto& md = modes[(size_t) mi];
        const int n = (int) presets.size();
        const bool is2D = (md.dims == 2);
        const bool isFileRecall = (recallMode != "params");
        const float* C = md.coords.data();

        auto distSq = [&] (int i) -> float {
            if (is2D)
            {
                float a0 = C[i * 2 + 0] - q[0];
                float a1 = C[i * 2 + 1] - q[1];
                return a0 * a0 + a1 * a1;
            }
            float a0 = C[i * 4 + 0] - q[0];
            float a1 = C[i * 4 + 1] - q[1];
            float a2 = C[i * 4 + 2] - q[2];
            float a3 = C[i * 4 + 3] - q[3];
            return a0 * a0 + a1 * a1 + a2 * a2 + a3 * a3;
        };

        if (! interpOn || isFileRecall)
        {
            int bestIdx = 0;
            float bestD2 = 1e30f;
            float curD2 = 1e30f;
            for (int i = 0; i < n; ++i)
            {
                float d2 = distSq (i);
                if (i == prevPresetIdx) curD2 = d2;
                if (d2 < bestD2) { bestD2 = d2; bestIdx = i; }
            }
            constexpr float kHysteresis = 0.006f;
            if (! force && prevPresetIdx >= 0 && bestIdx != prevPresetIdx)
            {
                if (std::sqrt (bestD2) + kHysteresis >= std::sqrt (curD2))
                    return res; // unchanged
            }
            if (! force && bestIdx == prevPresetIdx)
                return res;

            res.valid = true;
            res.anchorIdx = bestIdx;
            res.isMorph = false;
            res.indices = { bestIdx };
            res.weights = { 1.0f };
            const auto& pr = presets[(size_t) bestIdx];
            res.statusText = "[" + juce::String (bestIdx + 1) + "/" + juce::String (n) + "] "
                           + pr.category + ": " + pr.name;
            return res;
        }

        // Topology-Aware Discrete-Compatibility-Weighted IDW (POOL=12 -> top K=4 compatible)
        const int P = std::min (snapDiscrete ? 12 : 4, n);
        std::vector<int> poolIdx ((size_t) P, -1);
        std::vector<float> poolD2 ((size_t) P, 1e30f);

        for (int i = 0; i < n; ++i)
        {
            float dd = distSq (i);
            if (dd < poolD2[(size_t) (P - 1)])
            {
                int pos = P - 1;
                while (pos > 0 && dd < poolD2[(size_t) (pos - 1)])
                {
                    poolD2[(size_t) pos] = poolD2[(size_t) (pos - 1)];
                    poolIdx[(size_t) pos] = poolIdx[(size_t) (pos - 1)];
                    --pos;
                }
                poolD2[(size_t) pos] = dd;
                poolIdx[(size_t) pos] = i;
            }
        }

        const int anchor = poolIdx[0];
        const bool exactHit = std::sqrt (poolD2[0]) < 1e-4f;
        std::vector<float> candW ((size_t) P, 0.0f);

        for (int ci = 0; ci < P; ++ci)
        {
            if (exactHit)
            {
                candW[(size_t) ci] = (ci == 0) ? 1.0f : 0.0f;
                continue;
            }
            float dist = std::sqrt (poolD2[(size_t) ci]) + 1e-4f;
            float compat = 1.0f;
            if (snapDiscrete && ci > 0 && ! discreteIndices.empty())
            {
                int dDiff = 0;
                for (int di : discreteIndices)
                {
                    if (std::abs (getNormalizedParamValue (poolIdx[(size_t) ci], di)
                                - getNormalizedParamValue (anchor, di)) > 0.02f)
                        ++dDiff;
                }
                float dFrac = (float) dDiff / (float) discreteIndices.size();
                float pDiff = 0.0f;
                for (int pi : primaryTopoIndices)
                {
                    if (std::abs (getNormalizedParamValue (poolIdx[(size_t) ci], pi)
                                - getNormalizedParamValue (anchor, pi)) > 0.02f)
                    {
                        pDiff = 1.0f;
                        break;
                    }
                }
                compat = std::exp (-6.0f * dFrac - 3.0f * pDiff);
            }
            candW[(size_t) ci] = compat / std::pow (dist, 2.5f);
        }

        const int K = std::min (4, P);
        res.indices.push_back (anchor);
        res.weights.push_back (candW[0]);
        std::vector<bool> used ((size_t) P, false);
        used[0] = true;

        for (int k = 1; k < K; ++k)
        {
            int bestS = -1;
            float bestW = -1.0f;
            for (int s = 1; s < P; ++s)
            {
                if (! used[(size_t) s] && candW[(size_t) s] > bestW)
                {
                    bestW = candW[(size_t) s];
                    bestS = s;
                }
            }
            if (bestS < 0 || bestW <= 0.0f) break;
            used[(size_t) bestS] = true;
            res.indices.push_back (poolIdx[(size_t) bestS]);
            res.weights.push_back (bestW);
        }

        float wSum = 0.0f;
        for (float w : res.weights) wSum += w;
        if (wSum > 0.0f)
            for (float& w : res.weights) w /= wSum;

        res.valid = true;
        res.anchorIdx = anchor;
        res.isMorph = (res.indices.size() > 1 && res.weights[0] < 0.98f);
        const auto& pA = presets[(size_t) res.indices[0]];
        if (res.isMorph)
        {
            const auto& pB = presets[(size_t) res.indices[1]];
            res.statusText = "Morph: " + juce::String (juce::roundToInt (res.weights[0] * 100.0f)) + "% " + pA.name
                           + " + " + juce::String (juce::roundToInt (res.weights[1] * 100.0f)) + "% " + pB.name;
        }
        else
        {
            res.statusText = "[" + juce::String (anchor + 1) + "/" + juce::String (n) + "] "
                           + pA.category + ": " + pA.name;
        }
        return res;
    }
};

} // namespace tonemap
