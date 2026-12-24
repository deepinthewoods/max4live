#pragma once
#include <juce_core/juce_core.h>
#include <array>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace tndrum {

struct DrumSampleInfo {
    juce::String path;
    juce::String name;
    juce::String pack;
    juce::String category;
    bool isCC0 = false;
    int durationMs = 0;
    float trimMs = 0.0f;
    float anchorMs = 0.0f;
};

struct MappedPoint {
    int sampleIndex = -1;
    float ax = 0.5f;  // Semantic X: Dark -> Bright
    float ay = 0.5f;  // Semantic Y: Short -> Long
    float ux = 0.5f;  // UMAP X
    float uy = 0.5f;  // UMAP Y

    float getX(int mapMode) const noexcept { return mapMode == 0 ? ax : ux; }
    float getY(int mapMode) const noexcept { return mapMode == 0 ? ay : uy; }
};

struct CategoryMap {
    juce::String name;
    std::vector<MappedPoint> points;
    // Pre-bucketed 5x5 cells (cell = row * 5 + col, 0..24), sorted by distance from cell center
    // Index [mapMode (0=Axes, 1=UMAP)][cc0Only (0=All, 1=CC0)][cell (0..24)] -> list of indices into `points`
    std::array<std::array<std::array<std::vector<int>, 25>, 2>, 2> buckets;
};

class DrumCatalog {
public:
    static std::shared_ptr<const DrumCatalog> getShared(bool forceReload = false);
    static juce::File findCatalogFile();

    static const juce::StringArray& defaultCategories();

    bool loaded = false;
    juce::String loadedPath;
    std::vector<DrumSampleInfo> samples;
    std::vector<CategoryMap> categories;

    const CategoryMap* getCategory(int catIndex) const noexcept;
    const DrumSampleInfo* getSample(int sampleIndex) const noexcept;

    // Resolve (category, mapMode, cc0Only, cell 0..24, variation) -> index into CategoryMap::points (or -1)
    int resolvePointIndex(int catIndex, int mapMode, bool cc0Only, int cell, int variation, int* outBucketSize = nullptr, int* outWrappedVar = nullptr) const noexcept;

    // Find nearest point in category to normalized (nx, ny) in [0, 1]
    int findNearestPoint(int catIndex, int mapMode, bool cc0Only, float nx, float ny, int* outCell = nullptr, int* outVariation = nullptr) const noexcept;

    // Find a sample by path inside a category and return its (cell, variation, pointIndex)
    int findPointBySamplePath(int catIndex, int mapMode, bool cc0Only, const juce::String& path, int* outCell = nullptr, int* outVariation = nullptr) const noexcept;

    static int cellFromCoords(float x, float y) noexcept;

private:
    static std::shared_ptr<const DrumCatalog> loadFromFile(const juce::File& file);
    void buildBuckets();
};

} // namespace tndrum
