#include "DrumCatalog.h"
#include <algorithm>
#include <cmath>

namespace tndrum {

namespace {
std::mutex gCatalogMutex;
std::shared_ptr<const DrumCatalog> gSharedCatalog;
}

const juce::StringArray& DrumCatalog::defaultCategories() {
    static const juce::StringArray cats {
        "Kick",
        "Snare",
        "Clap",
        "Closed Hat",
        "Open Hat",
        "Hi-Hat (All)",
        "Tom",
        "Cymbal",
        "Rim / Stick",
        "Shaker / Tamb",
        "Perc / World",
        "808 / Sub",
        "FX / Electronic",
        "All Drums"
    };
    return cats;
}

int DrumCatalog::cellFromCoords(float x, float y) noexcept {
    int col = juce::jlimit(0, 4, static_cast<int>(std::floor(x * 5.0f)));
    // Row 0 = top (high Y = long/deep), Row 4 = bottom (low Y = short/tight)
    int row = juce::jlimit(0, 4, 4 - static_cast<int>(std::floor(y * 5.0f)));
    return row * 5 + col;
}

juce::File DrumCatalog::findCatalogFile() {
    // 1. %APPDATA%\DeepInTheWoods\TNDrumCell\drum_tonemap.json
    auto appData = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                       .getChildFile("DeepInTheWoods")
                       .getChildFile("TNDrumCell")
                       .getChildFile("drum_tonemap.json");
    if (appData.existsAsFile())
        return appData;

    // 2. Workspace data folder fallback
    juce::File wsFile("C:/Users/gubernetic/Documents/Ableton/desktop composing/vst-drumcell/data/drum_tonemap.json");
    if (wsFile.existsAsFile())
        return wsFile;

    // 3. Alongside plugin binary
    auto beside = juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                      .getParentDirectory()
                      .getChildFile("drum_tonemap.json");
    if (beside.existsAsFile())
        return beside;

    return appData;
}

std::shared_ptr<const DrumCatalog> DrumCatalog::getShared(bool forceReload) {
    std::lock_guard<std::mutex> lock(gCatalogMutex);
    if (!forceReload && gSharedCatalog != nullptr)
        return gSharedCatalog;

    auto file = findCatalogFile();
    gSharedCatalog = loadFromFile(file);
    return gSharedCatalog;
}

std::shared_ptr<const DrumCatalog> DrumCatalog::loadFromFile(const juce::File& file) {
    auto cat = std::make_shared<DrumCatalog>();
    cat->loadedPath = file.getFullPathName();

    // Always pre-populate default categories so dropdown indices never shift
    const auto& defCats = defaultCategories();
    cat->categories.resize(static_cast<size_t>(defCats.size()));
    for (int i = 0; i < defCats.size(); ++i)
        cat->categories[static_cast<size_t>(i)].name = defCats[i];

    if (!file.existsAsFile())
        return cat;

    auto parsed = juce::JSON::parse(file);
    auto* root = parsed.getDynamicObject();
    if (root == nullptr)
        return cat;

    if (auto* arr = root->getProperty("samples").getArray()) {
        cat->samples.reserve(static_cast<size_t>(arr->size()));
        for (const auto& item : *arr) {
            if (auto* obj = item.getDynamicObject()) {
                DrumSampleInfo info;
                info.path = obj->getProperty("p").toString();
                info.name = obj->getProperty("n").toString();
                info.pack = obj->getProperty("k").toString();
                info.category = obj->getProperty("c").toString();
                info.isCC0 = static_cast<int>(obj->getProperty("cc0")) != 0;
                info.durationMs = static_cast<int>(obj->getProperty("ms"));
                info.trimMs = obj->hasProperty("tr") ? static_cast<float>(static_cast<double>(obj->getProperty("tr"))) : 0.0f;
                info.anchorMs = obj->hasProperty("an") ? static_cast<float>(static_cast<double>(obj->getProperty("an"))) : 0.0f;
                cat->samples.push_back(std::move(info));
            }
        }
    }

    if (auto* mapsObj = root->getProperty("maps").getDynamicObject()) {
        for (auto& cmap : cat->categories) {
            auto prop = mapsObj->getProperty(cmap.name);
            if (auto* pts = prop.getArray()) {
                cmap.points.reserve(static_cast<size_t>(pts->size()));
                for (const auto& entry : *pts) {
                    if (auto* row = entry.getArray(); row != nullptr && row->size() >= 5) {
                        MappedPoint mp;
                        mp.sampleIndex = static_cast<int>((*row)[0]);
                        mp.ax = static_cast<float>(static_cast<double>((*row)[1]));
                        mp.ay = static_cast<float>(static_cast<double>((*row)[2]));
                        mp.ux = static_cast<float>(static_cast<double>((*row)[3]));
                        mp.uy = static_cast<float>(static_cast<double>((*row)[4]));
                        if (mp.sampleIndex >= 0 && mp.sampleIndex < static_cast<int>(cat->samples.size()))
                            cmap.points.push_back(mp);
                    }
                }
            }
        }
    }

    cat->buildBuckets();
    cat->loaded = !cat->samples.empty();
    return cat;
}

void DrumCatalog::buildBuckets() {
    for (auto& cmap : categories) {
        for (int mode = 0; mode < 2; ++mode) {
            for (int cc0Flag = 0; cc0Flag < 2; ++cc0Flag) {
                auto& cells = cmap.buckets[static_cast<size_t>(mode)][static_cast<size_t>(cc0Flag)];
                for (auto& b : cells)
                    b.clear();

                for (int pi = 0; pi < static_cast<int>(cmap.points.size()); ++pi) {
                    const auto& mp = cmap.points[static_cast<size_t>(pi)];
                    if (cc0Flag == 1 && !samples[static_cast<size_t>(mp.sampleIndex)].isCC0)
                        continue;
                    int c = cellFromCoords(mp.getX(mode), mp.getY(mode));
                    cells[static_cast<size_t>(c)].push_back(pi);
                }

                // Sort each bucket from cell center outward so variation 0 is the most central hit
                for (int c = 0; c < 25; ++c) {
                    int row = c / 5;
                    int col = c % 5;
                    float cx = (static_cast<float>(col) + 0.5f) / 5.0f;
                    float cy = (static_cast<float>(4 - row) + 0.5f) / 5.0f;
                    auto& b = cells[static_cast<size_t>(c)];
                    std::sort(b.begin(), b.end(), [&](int a, int d) {
                        const auto& pa = cmap.points[static_cast<size_t>(a)];
                        const auto& pd = cmap.points[static_cast<size_t>(d)];
                        float dxa = pa.getX(mode) - cx, dya = pa.getY(mode) - cy;
                        float dxd = pd.getX(mode) - cx, dyd = pd.getY(mode) - cy;
                        return (dxa * dxa + dya * dya) < (dxd * dxd + dyd * dyd);
                    });
                }
            }
        }
    }
}

const CategoryMap* DrumCatalog::getCategory(int catIndex) const noexcept {
    if (catIndex < 0 || catIndex >= static_cast<int>(categories.size()))
        return nullptr;
    return &categories[static_cast<size_t>(catIndex)];
}

const DrumSampleInfo* DrumCatalog::getSample(int sampleIndex) const noexcept {
    if (sampleIndex < 0 || sampleIndex >= static_cast<int>(samples.size()))
        return nullptr;
    return &samples[static_cast<size_t>(sampleIndex)];
}

int DrumCatalog::resolvePointIndex(int catIndex, int mapMode, bool cc0Only, int cell, int variation,
                                   int* outBucketSize, int* outWrappedVar) const noexcept {
    const auto* cmap = getCategory(catIndex);
    if (cmap == nullptr || cmap->points.empty()) {
        if (outBucketSize) *outBucketSize = 0;
        if (outWrappedVar) *outWrappedVar = 0;
        return -1;
    }

    int m = juce::jlimit(0, 1, mapMode);
    int f = cc0Only ? 1 : 0;
    int c = juce::jlimit(0, 24, cell);
    const auto& bucket = cmap->buckets[static_cast<size_t>(m)][static_cast<size_t>(f)][static_cast<size_t>(c)];

    if (!bucket.empty()) {
        int bsz = static_cast<int>(bucket.size());
        int wv = ((variation % bsz) + bsz) % bsz;
        if (outBucketSize) *outBucketSize = bsz;
        if (outWrappedVar) *outWrappedVar = wv;
        return bucket[static_cast<size_t>(wv)];
    }

    // If that exact cell is empty (e.g. CC0-only filter), gracefully pick nearest populated point to cell center
    int row = c / 5;
    int col = c % 5;
    float cx = (static_cast<float>(col) + 0.5f) / 5.0f;
    float cy = (static_cast<float>(4 - row) + 0.5f) / 5.0f;
    int near = findNearestPoint(catIndex, m, cc0Only, cx, cy, nullptr, nullptr);
    if (outBucketSize) *outBucketSize = near >= 0 ? 1 : 0;
    if (outWrappedVar) *outWrappedVar = 0;
    return near;
}

int DrumCatalog::findNearestPoint(int catIndex, int mapMode, bool cc0Only, float nx, float ny,
                                  int* outCell, int* outVariation) const noexcept {
    const auto* cmap = getCategory(catIndex);
    if (cmap == nullptr || cmap->points.empty())
        return -1;

    int m = juce::jlimit(0, 1, mapMode);
    int bestPi = -1;
    float bestDist = 1e9f;

    for (int pi = 0; pi < static_cast<int>(cmap->points.size()); ++pi) {
        const auto& mp = cmap->points[static_cast<size_t>(pi)];
        if (cc0Only && !samples[static_cast<size_t>(mp.sampleIndex)].isCC0)
            continue;
        float dx = mp.getX(m) - nx;
        float dy = mp.getY(m) - ny;
        float d2 = dx * dx + dy * dy;
        if (d2 < bestDist) {
            bestDist = d2;
            bestPi = pi;
        }
    }

    if (bestPi >= 0 && (outCell != nullptr || outVariation != nullptr)) {
        const auto& mp = cmap->points[static_cast<size_t>(bestPi)];
        int c = cellFromCoords(mp.getX(m), mp.getY(m));
        if (outCell) *outCell = c;
        if (outVariation) {
            int f = cc0Only ? 1 : 0;
            const auto& bucket = cmap->buckets[static_cast<size_t>(m)][static_cast<size_t>(f)][static_cast<size_t>(c)];
            int v = 0;
            for (int i = 0; i < static_cast<int>(bucket.size()); ++i) {
                if (bucket[static_cast<size_t>(i)] == bestPi) {
                    v = i;
                    break;
                }
            }
            *outVariation = v;
        }
    }
    return bestPi;
}

int DrumCatalog::findPointBySamplePath(int catIndex, int mapMode, bool cc0Only, const juce::String& path,
                                       int* outCell, int* outVariation) const noexcept {
    const auto* cmap = getCategory(catIndex);
    if (cmap == nullptr || path.isEmpty())
        return -1;
    int m = juce::jlimit(0, 1, mapMode);
    int f = cc0Only ? 1 : 0;

    for (int pi = 0; pi < static_cast<int>(cmap->points.size()); ++pi) {
        const auto& mp = cmap->points[static_cast<size_t>(pi)];
        const auto& s = samples[static_cast<size_t>(mp.sampleIndex)];
        if (cc0Only && !s.isCC0)
            continue;
        if (s.path.equalsIgnoreCase(path)) {
            int c = cellFromCoords(mp.getX(m), mp.getY(m));
            if (outCell) *outCell = c;
            if (outVariation) {
                const auto& bucket = cmap->buckets[static_cast<size_t>(m)][static_cast<size_t>(f)][static_cast<size_t>(c)];
                int v = 0;
                for (int i = 0; i < static_cast<int>(bucket.size()); ++i) {
                    if (bucket[static_cast<size_t>(i)] == pi) {
                        v = i;
                        break;
                    }
                }
                *outVariation = v;
            }
            return pi;
        }
    }
    return -1;
}

} // namespace tndrum
