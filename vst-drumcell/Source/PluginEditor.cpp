#include "PluginEditor.h"
#include <cmath>

namespace {
const juce::Colour kBgDark      { 0xff111419 };
const juce::Colour kPanelBg     { 0xff181d25 };
const juce::Colour kStripBg     { 0xff141820 };
const juce::Colour kBorderCol   { 0xff2b3340 };
const juce::Colour kAccentCyan  { 0xff38bdf8 };
const juce::Colour kAccentGold  { 0xfff59e0b };
const juce::Colour kTextMain    { 0xffe8eef6 };
const juce::Colour kTextMuted   { 0xff8b97a8 };

const std::array<juce::Colour, 6> kLayerColours {{
    juce::Colour(0xff38bdf8), // L1 Cyan
    juce::Colour(0xfff59e0b), // L2 Amber/Gold
    juce::Colour(0xff34d399), // L3 Emerald
    juce::Colour(0xfff472b6), // L4 Pink/Coral
    juce::Colour(0xffa78bfa), // L5 Violet
    juce::Colour(0xfffb7185), // L6 Rose
}};

juce::Colour toneColour(float nx, float ny) noexcept {
    float hue = 0.62f - 0.56f * juce::jlimit(0.0f, 1.0f, nx);
    float sat = 0.68f + 0.18f * (1.0f - ny);
    float bri = 0.66f + 0.28f * nx;
    return juce::Colour::fromHSV(hue, sat, bri, 0.84f);
}
} // namespace

// =============================================================================
// DrumMapCanvas — 2D Tone Map + 5x5 Grid Overlay + 6-Layer Markers + Hover
// =============================================================================

DrumMapCanvas::DrumMapCanvas(TNDrumCellProcessor& proc) : processor(proc) {
    setOpaque(true);
    setMouseCursor(juce::MouseCursor::CrosshairCursor);
}

juce::Rectangle<float> DrumMapCanvas::getPlotArea() const noexcept {
    return getLocalBounds().toFloat().reduced(26.0f, 18.0f).withTrimmedLeft(10.0f).withTrimmedBottom(6.0f);
}

juce::Point<float> DrumMapCanvas::mapToScreen(float nx, float ny, juce::Rectangle<float> area) const noexcept {
    float vx = 0.5f + (nx - viewCx) * zoom;
    float vy = 0.5f + (ny - viewCy) * zoom;
    return {
        area.getX() + vx * area.getWidth(),
        area.getBottom() - vy * area.getHeight()
    };
}

juce::Point<float> DrumMapCanvas::screenToMap(juce::Point<float> pt, juce::Rectangle<float> area) const noexcept {
    float vx = (pt.x - area.getX()) / juce::jmax(1.0f, area.getWidth());
    float vy = (area.getBottom() - pt.y) / juce::jmax(1.0f, area.getHeight());
    return {
        viewCx + (vx - 0.5f) / zoom,
        viewCy + (vy - 0.5f) / zoom
    };
}

void DrumMapCanvas::resetView() {
    zoom = 1.0f;
    viewCx = 0.5f;
    viewCy = 0.5f;
    repaint();
}

int DrumMapCanvas::hitTestNearest(juce::Point<float> screenPt, float maxPixelDist) const {
    auto cat = processor.getCatalog();
    if (!cat || !cat->loaded) return -1;
    auto snap = processor.getSnapshot();
    const auto& ls = snap.layers[static_cast<size_t>(snap.activeLayer)];
    const auto* cmap = cat->getCategory(ls.categoryIndex);
    if (!cmap || cmap->points.empty()) return -1;

    const auto area = getPlotArea();
    const float maxD2 = maxPixelDist * maxPixelDist;
    int bestPi = -1;
    float bestD2 = maxD2;

    for (int pi = 0; pi < static_cast<int>(cmap->points.size()); ++pi) {
        const auto& mp = cmap->points[static_cast<size_t>(pi)];
        if (snap.cc0Only && !cat->samples[static_cast<size_t>(mp.sampleIndex)].isCC0)
            continue;
        auto sp = mapToScreen(mp.getX(snap.mapMode), mp.getY(snap.mapMode), area);
        float dx = sp.x - screenPt.x;
        float dy = sp.y - screenPt.y;
        float d2 = dx * dx + dy * dy;
        if (d2 < bestD2) {
            bestD2 = d2;
            bestPi = pi;
        }
    }
    return bestPi;
}

void DrumMapCanvas::paint(juce::Graphics& g) {
    g.fillAll(kBgDark);
    const auto area = getPlotArea();

    g.setColour(juce::Colour(0xff141922));
    g.fillRoundedRectangle(area, 6.0f);

    auto cat = processor.getCatalog();
    auto snap = processor.getSnapshot();
    const int activeL = snap.activeLayer;
    const auto& activeLs = snap.layers[static_cast<size_t>(activeL)];
    const auto layerCol = kLayerColours[static_cast<size_t>(activeL)];

    {
        juce::Graphics::ScopedSaveState ss(g);
        g.reduceClipRegion(area.toNearestInt());

        // Draw 5x5 grid cells
        for (int row = 0; row < 5; ++row) {
            for (int col = 0; col < 5; ++col) {
                int cellIdx = row * 5 + col;
                float x0 = static_cast<float>(col) * 0.2f;
                float x1 = x0 + 0.2f;
                float y0 = static_cast<float>(4 - row) * 0.2f;
                float y1 = y0 + 0.2f;

                auto tl = mapToScreen(x0, y1, area);
                auto br = mapToScreen(x1, y0, area);
                juce::Rectangle<float> cellRect(tl.x, tl.y, br.x - tl.x, br.y - tl.y);

                if (activeLs.enabled && cellIdx == activeLs.cell) {
                    g.setColour(layerCol.withAlpha(0.11f));
                    g.fillRect(cellRect);
                }

                g.setColour(kBorderCol.withAlpha(0.55f));
                g.drawRect(cellRect, 1.0f);

                if (cellRect.getWidth() > 42.0f && cellRect.getHeight() > 28.0f) {
                    int bsz = 0;
                    if (cat && cat->loaded) {
                        if (const auto* cm = cat->getCategory(activeLs.categoryIndex))
                            bsz = static_cast<int>(cm->buckets[static_cast<size_t>(juce::jlimit(0, 1, snap.mapMode))]
                                                             [snap.cc0Only ? 1 : 0][static_cast<size_t>(cellIdx)].size());
                    }
                    g.setColour((activeLs.enabled && cellIdx == activeLs.cell) ? layerCol.withAlpha(0.9f) : kTextMuted.withAlpha(0.45f));
                    g.setFont(juce::FontOptions(10.0f));
                    g.drawText(juce::String(cellIdx + 1) + (bsz > 0 ? " (" + juce::String(bsz) + ")" : ""),
                               cellRect.reduced(4.0f, 2.0f), juce::Justification::topLeft, false);
                }
            }
        }

        // Active cell border highlight in active layer's color
        if (activeLs.enabled) {
            int row = activeLs.cell / 5;
            int col = activeLs.cell % 5;
            auto tl = mapToScreen(static_cast<float>(col) * 0.2f, static_cast<float>(5 - row) * 0.2f, area);
            auto br = mapToScreen(static_cast<float>(col + 1) * 0.2f, static_cast<float>(4 - row) * 0.2f, area);
            g.setColour(layerCol.withAlpha(0.8f));
            g.drawRect(juce::Rectangle<float>(tl.x, tl.y, br.x - tl.x, br.y - tl.y), 1.8f);
        }

        if (cat && cat->loaded) {
            if (const auto* cmap = cat->getCategory(activeLs.categoryIndex)) {
                const float dotR = juce::jlimit(2.2f, 5.2f, 2.4f + std::sqrt(zoom) * 0.8f);
                for (int pi = 0; pi < static_cast<int>(cmap->points.size()); ++pi) {
                    const auto& mp = cmap->points[static_cast<size_t>(pi)];
                    if (snap.cc0Only && !cat->samples[static_cast<size_t>(mp.sampleIndex)].isCC0)
                        continue;
                    float nx = mp.getX(snap.mapMode);
                    float ny = mp.getY(snap.mapMode);
                    auto sp = mapToScreen(nx, ny, area);
                    if (!area.expanded(8.0f).contains(sp))
                        continue;
                    g.setColour(toneColour(nx, ny));
                    g.fillEllipse(sp.x - dotR, sp.y - dotR, dotR * 2.0f, dotR * 2.0f);
                }

                // Secondary markers for OTHER enabled layers sharing this category!
                for (int li = 0; li < TNDrumCellProcessor::kNumLayers; ++li) {
                    if (li == activeL) continue;
                    const auto& ols = snap.layers[static_cast<size_t>(li)];
                    if (!ols.enabled || ols.categoryIndex != activeLs.categoryIndex) continue;
                    if (ols.pointIndex < 0 || ols.pointIndex >= static_cast<int>(cmap->points.size())) continue;
                    const auto& mp = cmap->points[static_cast<size_t>(ols.pointIndex)];
                    auto sp = mapToScreen(mp.getX(snap.mapMode), mp.getY(snap.mapMode), area);
                    auto col = kLayerColours[static_cast<size_t>(li)];
                    g.setColour(col.withAlpha(ols.muted ? 0.35f : 0.9f));
                    g.drawEllipse(sp.x - 6.5f, sp.y - 6.5f, 13.0f, 13.0f, 1.8f);
                    g.setFont(juce::FontOptions(9.5f).withStyle("Bold"));
                    g.drawText("L" + juce::String(li + 1), static_cast<int>(sp.x + 7), static_cast<int>(sp.y - 12), 20, 12, juce::Justification::centredLeft);
                }

                // Hovered dot ring
                if (hoveredPoint >= 0 && hoveredPoint < static_cast<int>(cmap->points.size())) {
                    const auto& mp = cmap->points[static_cast<size_t>(hoveredPoint)];
                    auto sp = mapToScreen(mp.getX(snap.mapMode), mp.getY(snap.mapMode), area);
                    g.setColour(juce::Colours::white.withAlpha(0.85f));
                    g.drawEllipse(sp.x - 7.5f, sp.y - 7.5f, 15.0f, 15.0f, 1.5f);
                }

                // Active layer's selected dot
                if (activeLs.enabled && activeLs.pointIndex >= 0 && activeLs.pointIndex < static_cast<int>(cmap->points.size())) {
                    const auto& mp = cmap->points[static_cast<size_t>(activeLs.pointIndex)];
                    auto sp = mapToScreen(mp.getX(snap.mapMode), mp.getY(snap.mapMode), area);
                    float pulse = 1.0f + processor.lastOutputPeak.load(std::memory_order_relaxed) * 4.5f;
                    g.setColour(layerCol.withAlpha(0.32f));
                    g.fillEllipse(sp.x - 10.0f - pulse, sp.y - 10.0f - pulse, 20.0f + pulse * 2.0f, 20.0f + pulse * 2.0f);
                    g.setColour(layerCol);
                    g.fillEllipse(sp.x - 4.5f, sp.y - 4.5f, 9.0f, 9.0f);
                    g.setColour(juce::Colours::white);
                    g.drawEllipse(sp.x - 8.0f, sp.y - 8.0f, 16.0f, 16.0f, 2.0f);
                }

                // Floating hover tooltip pill
                if (hoveredPoint >= 0 && hoveredPoint < static_cast<int>(cmap->points.size())) {
                    const auto& mp = cmap->points[static_cast<size_t>(hoveredPoint)];
                    if (const auto* s = cat->getSample(mp.sampleIndex)) {
                        int hCell = tndrum::DrumCatalog::cellFromCoords(mp.getX(snap.mapMode), mp.getY(snap.mapMode));
                        juce::String tip = s->name + "  [" + s->pack + " • " + juce::String(s->durationMs)
                                           + "ms • an:" + juce::String(s->anchorMs, 1) + "ms • C" + juce::String(hCell + 1)
                                           + (s->isCC0 ? " • CC0]" : "]");
                        g.setFont(juce::FontOptions(11.5f));
                        float tw = juce::jmin(area.getWidth() - 16.0f,
                                              juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), tip) + 18.0f);
                        float tx = juce::jlimit(area.getX() + 6.0f, area.getRight() - tw - 6.0f, lastHoverScreen.x + 12.0f);
                        float ty = lastHoverScreen.y - 28.0f;
                        if (ty < area.getY() + 6.0f) ty = lastHoverScreen.y + 14.0f;
                        juce::Rectangle<float> box(tx, ty, tw, 22.0f);
                        g.setColour(juce::Colour(0xee0d1117));
                        g.fillRoundedRectangle(box, 4.0f);
                        g.setColour(layerCol.withAlpha(0.8f));
                        g.drawRoundedRectangle(box, 4.0f, 1.0f);
                        g.setColour(kTextMain);
                        g.drawText(tip, box.reduced(8.0f, 0.0f), juce::Justification::centredLeft, true);
                    }
                }
            }
        } else {
            g.setColour(kTextMuted);
            g.setFont(juce::FontOptions(14.0f));
            g.drawText("No drum_tonemap.json found.\nRun analyze_drums.py then click Reload.",
                       area.toNearestInt(), juce::Justification::centred);
        }
    }

    g.setColour(kBorderCol);
    g.drawRoundedRectangle(area, 6.0f, 1.2f);

    g.setFont(juce::FontOptions(10.0f));
    g.setColour(kTextMuted);
    if (snap.mapMode == 0) {
        g.drawText("DARK / WARM", area.getX(), area.getBottom() + 2.0f, 120.0f, 15.0f, juce::Justification::centredLeft);
        g.drawText("BRIGHT / SNAPPY", area.getRight() - 130.0f, area.getBottom() + 2.0f, 130.0f, 15.0f, juce::Justification::centredRight);
        g.drawText("LONG", 2.0f, area.getY(), 32.0f, 18.0f, juce::Justification::centred);
        g.drawText("SHORT", 2.0f, area.getBottom() - 18.0f, 32.0f, 18.0f, juce::Justification::centred);
    } else {
        g.drawText("UMAP SIMILARITY", area.getX(), area.getBottom() + 2.0f, area.getWidth(), 15.0f, juce::Justification::centred);
    }
}

void DrumMapCanvas::mouseMove(const juce::MouseEvent& e) {
    lastHoverScreen = e.position;
    int near = hitTestNearest(e.position, 26.0f);
    if (near != hoveredPoint) {
        hoveredPoint = near;
        repaint();
    }

    if (processor.hoverAudition.load() && near >= 0 && near != lastAuditionedPoint) {
        auto now = juce::Time::getMillisecondCounter();
        if (now - lastHoverAuditionMs >= 85) {
            lastHoverAuditionMs = now;
            lastAuditionedPoint = near;
            processor.selectPoint(near, true);
        }
    }
}

void DrumMapCanvas::mouseDown(const juce::MouseEvent& e) {
    if (e.mods.isMiddleButtonDown() || (e.mods.isShiftDown() && e.mods.isLeftButtonDown())) {
        isPanning = true;
        panStartMouse = e.position;
        panStartCx = viewCx;
        panStartCy = viewCy;
        return;
    }

    const auto area = getPlotArea();
    if (!area.contains(e.position))
        return;

    auto mpt = screenToMap(e.position, area);
    if (e.mods.isRightButtonDown()) {
        int cell = tndrum::DrumCatalog::cellFromCoords(mpt.x, mpt.y);
        processor.selectCellOrCycle(cell, true);
        repaint();
        return;
    }

    int near = hitTestNearest(e.position, 28.0f);
    if (near >= 0) {
        lastAuditionedPoint = near;
        processor.selectPoint(near, true);
    } else {
        int cell = tndrum::DrumCatalog::cellFromCoords(mpt.x, mpt.y);
        processor.selectCellOrCycle(cell, true);
    }
    repaint();
}

void DrumMapCanvas::mouseDrag(const juce::MouseEvent& e) {
    if (isPanning) {
        const auto area = getPlotArea();
        float dx = (e.position.x - panStartMouse.x) / juce::jmax(1.0f, area.getWidth()) / zoom;
        float dy = (e.position.y - panStartMouse.y) / juce::jmax(1.0f, area.getHeight()) / zoom;
        viewCx = juce::jlimit(0.05f, 0.95f, panStartCx - dx);
        viewCy = juce::jlimit(0.05f, 0.95f, panStartCy + dy);
        repaint();
        return;
    }

    lastHoverScreen = e.position;
    int near = hitTestNearest(e.position, 26.0f);
    if (near >= 0 && near != lastAuditionedPoint) {
        auto now = juce::Time::getMillisecondCounter();
        if (now - lastHoverAuditionMs >= 80) {
            lastHoverAuditionMs = now;
            lastAuditionedPoint = near;
            hoveredPoint = near;
            processor.selectPoint(near, true);
            repaint();
        }
    }
}

void DrumMapCanvas::mouseUp(const juce::MouseEvent&) { isPanning = false; }
void DrumMapCanvas::mouseExit(const juce::MouseEvent&) { hoveredPoint = -1; repaint(); }
void DrumMapCanvas::mouseDoubleClick(const juce::MouseEvent&) { resetView(); }

void DrumMapCanvas::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) {
    const auto area = getPlotArea();
    if (!area.contains(e.position))
        return;
    auto before = screenToMap(e.position, area);
    float factor = (wheel.deltaY > 0.0f) ? 1.25f : 0.8f;
    zoom = juce::jlimit(1.0f, 8.0f, zoom * factor);
    if (zoom <= 1.02f) {
        zoom = 1.0f;
        viewCx = 0.5f;
        viewCy = 0.5f;
    } else {
        auto after = screenToMap(e.position, area);
        viewCx = juce::jlimit(0.05f, 0.95f, viewCx + (before.x - after.x));
        viewCy = juce::jlimit(0.05f, 0.95f, viewCy + (before.y - after.y));
    }
    repaint();
}

// =============================================================================
// TNDrumCellEditor
// =============================================================================

TNDrumCellEditor::TNDrumCellEditor(TNDrumCellProcessor& proc)
    : AudioProcessorEditor(&proc), processor(proc), mapCanvas(proc) {
    setResizable(true, true);
    setResizeLimits(680, 500, 1600, 1080);

    auto& apvts = processor.getAPVTS();

    categoryBox.addItemList(tndrum::DrumCatalog::defaultCategories(), 1);
    categoryAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(apvts, "category", categoryBox);
    addAndMakeVisible(categoryBox);

    mapModeBox.addItemList({ "Axes", "UMAP" }, 1);
    mapModeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(apvts, "mapMode", mapModeBox);
    addAndMakeVisible(mapModeBox);

    alignBox.addItemList({ "Smart Align", "Tight (0ms)", "Raw" }, 1);
    alignAtt = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(apvts, "alignMode", alignBox);
    addAndMakeVisible(alignBox);

    autoPhaseAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(apvts, "autoPhase", autoPhaseBtn);
    addAndMakeVisible(autoPhaseBtn);

    cc0Att = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(apvts, "cc0Only", cc0Btn);
    addAndMakeVisible(cc0Btn);

    hoverBtn.setToggleState(processor.hoverAudition.load(), juce::dontSendNotification);
    hoverBtn.onClick = [this] { processor.hoverAudition.store(hoverBtn.getToggleState()); };
    addAndMakeVisible(hoverBtn);

    auditionBtn.onClick = [this] { processor.triggerAudition(0.9f, -1); };
    addAndMakeVisible(auditionBtn);

    expandBtn.onClick = [this] { applyExpandState(!processor.largeMode.load()); };
    addAndMakeVisible(expandBtn);

    reloadBtn.onClick = [this] {
        processor.reloadCatalog();
        updateLayerStripAndBanner();
        mapCanvas.repaint();
    };
    addAndMakeVisible(reloadBtn);

    // 6-layer tab bar
    for (int i = 0; i < TNDrumCellProcessor::kNumLayers; ++i) {
        auto& tab = layerTabs[static_cast<size_t>(i)];
        tab.selectBtn.onClick = [this, i] { processor.setActiveLayer(i); };
        tab.muteBtn.onClick = [this, i] { processor.toggleLayerMute(i); };
        tab.clearBtn.onClick = [this, i] { processor.clearLayer(i); };
        addAndMakeVisible(tab.selectBtn);
        addAndMakeVisible(tab.muteBtn);
        addAndMakeVisible(tab.clearBtn);
    }

    addAndMakeVisible(mapCanvas);

    // Active sample strip
    sampleInfoLabel.setColour(juce::Label::textColourId, kTextMain);
    sampleInfoLabel.setFont(juce::FontOptions(12.0f));
    sampleInfoLabel.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(sampleInfoLabel);

    phaseInvAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(apvts, "phaseInvert", phaseInvBtn);
    addAndMakeVisible(phaseInvBtn);

    prevVarBtn.onClick = [this] { processor.stepVariation(-1, true); };
    nextVarBtn.onClick = [this] { processor.stepVariation(1, true); };
    rndBtn.onClick = [this] { processor.randomizeSample(true); };
    resetZoomBtn.onClick = [this] { mapCanvas.resetView(); };
    addAndMakeVisible(prevVarBtn);
    addAndMakeVisible(nextVarBtn);
    addAndMakeVisible(rndBtn);
    addAndMakeVisible(resetZoomBtn);

    const std::array<std::pair<const char*, const char*>, 9> kSpecs {{
        { "level",   "Level" },
        { "pitch",   "Pitch" },
        { "offset",  "Offset" },
        { "attack",  "Attack" },
        { "decay",   "Decay" },
        { "tone",    "Tone" },
        { "drive",   "Drive" },
        { "velSens", "Vel" },
        { "gain",    "Master" },
    }};

    for (size_t i = 0; i < knobs.size(); ++i) {
        auto& k = knobs[i];
        k.slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        k.slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 56, 15);
        k.slider.setColour(juce::Slider::rotarySliderFillColourId, i < 6 ? kAccentCyan : kAccentGold);
        k.slider.setColour(juce::Slider::thumbColourId, juce::Colours::white);
        k.slider.setColour(juce::Slider::textBoxTextColourId, kTextMain);
        k.slider.setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        addAndMakeVisible(k.slider);

        k.label.setText(kSpecs[i].second, juce::dontSendNotification);
        k.label.setJustificationType(juce::Justification::centred);
        k.label.setColour(juce::Label::textColourId, kTextMuted);
        k.label.setFont(juce::FontOptions(10.5f));
        addAndMakeVisible(k.label);

        k.attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(apvts, kSpecs[i].first, k.slider);
    }

    applyExpandState(processor.largeMode.load());
    updateLayerStripAndBanner();
    startTimerHz(20);
}

TNDrumCellEditor::~TNDrumCellEditor() { stopTimer(); }

void TNDrumCellEditor::applyExpandState(bool expanded) {
    processor.largeMode.store(expanded);
    expandBtn.setButtonText(expanded ? "Compact" : "Large Map");
    if (expanded)
        setSize(1180, 800);
    else
        setSize(760, 560);
}

void TNDrumCellEditor::paint(juce::Graphics& g) {
    g.fillAll(kBgDark);

    // Header row
    g.setColour(kPanelBg);
    g.fillRect(0, 0, getWidth(), 42);
    g.setColour(kBorderCol);
    g.drawHorizontalLine(42, 0.0f, static_cast<float>(getWidth()));

    g.setColour(kAccentCyan);
    g.setFont(juce::FontOptions(13.5f).withStyle("Bold"));
    g.drawText("TN DRUM CELL", 10, 7, 108, 28, juce::Justification::centredLeft);

    // 6-layer tab bar background
    g.setColour(kStripBg);
    g.fillRect(0, 43, getWidth(), 32);
    g.setColour(kBorderCol);
    g.drawHorizontalLine(75, 0.0f, static_cast<float>(getWidth()));

    // Bottom panel background
    const int bottomH = 122;
    g.setColour(kPanelBg);
    g.fillRect(0, getHeight() - bottomH, getWidth(), bottomH);
    g.setColour(kBorderCol);
    g.drawHorizontalLine(getHeight() - bottomH, 0.0f, static_cast<float>(getWidth()));
}

void TNDrumCellEditor::resized() {
    const int w = getWidth();
    const int h = getHeight();

    // Header controls
    int x = 118;
    categoryBox.setBounds(x, 8, 114, 25); x += 118;
    mapModeBox.setBounds(x, 8, 68, 25); x += 72;
    alignBox.setBounds(x, 8, 96, 25); x += 100;
    autoPhaseBtn.setBounds(x, 8, 66, 25); x += 66;
    cc0Btn.setBounds(x, 8, 48, 25); x += 48;
    hoverBtn.setBounds(x, 8, 60, 25);

    int rx = w - 8;
    reloadBtn.setBounds(rx - 48, 8, 48, 25); rx -= 52;
    expandBtn.setBounds(rx - 74, 8, 74, 25); rx -= 78;
    auditionBtn.setBounds(rx - 44, 8, 44, 25);

    // 6-layer strip (y=46, h=26)
    const int tabGap = 6;
    const int tabW = (w - 16 - tabGap * (TNDrumCellProcessor::kNumLayers - 1)) / TNDrumCellProcessor::kNumLayers;
    for (int i = 0; i < TNDrumCellProcessor::kNumLayers; ++i) {
        int tx = 8 + i * (tabW + tabGap);
        auto& tab = layerTabs[static_cast<size_t>(i)];
        int ctrlW = (i == 0) ? 22 : 42;
        tab.selectBtn.setBounds(tx, 46, juce::jmax(30, tabW - ctrlW), 26);
        tab.muteBtn.setBounds(tx + tabW - ctrlW, 46, 20, 26);
        if (i > 0) {
            tab.clearBtn.setVisible(true);
            tab.clearBtn.setBounds(tx + tabW - 20, 46, 20, 26);
        } else {
            tab.clearBtn.setVisible(false);
        }
    }

    const int bottomH = 122;
    mapCanvas.setBounds(6, 77, w - 12, h - 77 - bottomH - 2);

    // Active sample readout bar
    int yInfo = h - bottomH + 6;
    int btnX = w - 10;
    resetZoomBtn.setBounds(btnX - 32, yInfo, 32, 22); btnX -= 36;
    rndBtn.setBounds(btnX - 38, yInfo, 38, 22); btnX -= 42;
    nextVarBtn.setBounds(btnX - 28, yInfo, 28, 22); btnX -= 32;
    prevVarBtn.setBounds(btnX - 28, yInfo, 28, 22); btnX -= 34;
    phaseInvBtn.setBounds(btnX - 56, yInfo, 56, 22); btnX -= 60;
    sampleInfoLabel.setBounds(12, yInfo, juce::jmax(100, btnX - 16), 22);

    // 9 shaping knobs
    int yKnob = yInfo + 26;
    int knobH = bottomH - 35;
    int cellW = (w - 20) / static_cast<int>(knobs.size());
    for (size_t i = 0; i < knobs.size(); ++i) {
        int kx = 10 + static_cast<int>(i) * cellW;
        knobs[i].label.setBounds(kx, yKnob, cellW, 14);
        knobs[i].slider.setBounds(kx + 2, yKnob + 13, cellW - 4, knobH - 13);
    }
}

void TNDrumCellEditor::updateLayerStripAndBanner() {
    auto snap = processor.getSnapshot();
    const int activeL = snap.activeLayer;

    for (int i = 0; i < TNDrumCellProcessor::kNumLayers; ++i) {
        const auto& ls = snap.layers[static_cast<size_t>(i)];
        auto& tab = layerTabs[static_cast<size_t>(i)];
        auto col = kLayerColours[static_cast<size_t>(i)];

        juce::String lbl = "L" + juce::String(i + 1) + ": ";
        if (ls.enabled && ls.sampleName.isNotEmpty())
            lbl += ls.sampleName.substring(0, 12);
        else
            lbl += "(empty)";

        tab.selectBtn.setButtonText(lbl);
        if (i == activeL) {
            tab.selectBtn.setColour(juce::TextButton::buttonColourId, col.withAlpha(0.32f));
            tab.selectBtn.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
        } else if (ls.enabled) {
            tab.selectBtn.setColour(juce::TextButton::buttonColourId, col.withAlpha(0.12f));
            tab.selectBtn.setColour(juce::TextButton::textColourOffId, kTextMain);
        } else {
            tab.selectBtn.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff1b2029));
            tab.selectBtn.setColour(juce::TextButton::textColourOffId, kTextMuted);
        }

        tab.muteBtn.setColour(juce::TextButton::buttonColourId,
                              ls.muted ? juce::Colour(0xffb91c1c) : juce::Colour(0xff232a36));
    }

    const auto& ls = snap.layers[static_cast<size_t>(activeL)];
    if (!ls.enabled || ls.sampleName.isEmpty()) {
        sampleInfoLabel.setText("Layer " + juce::String(activeL + 1) + " is empty — click any dot on the 2D map to add a drum layer",
                                juce::dontSendNotification);
    } else {
        juce::String txt = "L" + juce::String(activeL + 1) + ": " + ls.sampleName
                           + "  |  " + ls.packName
                           + "  |  C" + juce::String(ls.cell + 1)
                           + " (" + juce::String(ls.variation + 1) + "/" + juce::String(juce::jmax(1, ls.bucketSize)) + ")"
                           + "  |  " + juce::String(ls.durationMs) + "ms"
                           + " (an:" + juce::String(ls.anchorMs, 1) + "ms)";
        if (ls.autoPhaseFlipped)
            txt += "  [Auto-Ø]";
        sampleInfoLabel.setText(txt, juce::dontSendNotification);
    }
}

void TNDrumCellEditor::timerCallback() {
    uint32_t rev = processor.stateRevision.load(std::memory_order_acquire);
    if (rev != lastSeenRev) {
        lastSeenRev = rev;
        updateLayerStripAndBanner();
        mapCanvas.repaint();
    } else if (processor.lastOutputPeak.load(std::memory_order_relaxed) > 0.02f) {
        mapCanvas.repaint();
    }
}
