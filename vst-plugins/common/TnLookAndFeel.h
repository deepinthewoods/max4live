#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace tnui {

inline const juce::Colour kBg        (0xff11141a);
inline const juce::Colour kPanel     (0xff1a1f29);
inline const juce::Colour kPanelDark (0xff141820);
inline const juce::Colour kPanelEdge (0xff2c3445);
inline const juce::Colour kAmber     (0xfff2b441);
inline const juce::Colour kTeal      (0xff4ce0b3);
inline const juce::Colour kCoral     (0xfff06464);
inline const juce::Colour kSky       (0xff59b4ff);
inline const juce::Colour kGreen     (0xff49d17d);
inline const juce::Colour kText      (0xffe8edf5);
inline const juce::Colour kMuted     (0xff8c96a8);

class TnLookAndFeel : public juce::LookAndFeel_V4
{
public:
    TnLookAndFeel()
    {
        setColour (juce::ResizableWindow::backgroundColourId, kBg);
        setColour (juce::ComboBox::backgroundColourId, kPanel);
        setColour (juce::ComboBox::outlineColourId, kPanelEdge);
        setColour (juce::ComboBox::textColourId, kText);
        setColour (juce::PopupMenu::backgroundColourId, kPanel);
        setColour (juce::PopupMenu::textColourId, kText);
        setColour (juce::PopupMenu::highlightedBackgroundColourId, kAmber.withAlpha (0.25f));
        setColour (juce::TextButton::buttonColourId, kPanel);
        setColour (juce::TextButton::buttonOnColourId, kAmber.withAlpha (0.28f));
        setColour (juce::TextButton::textColourOffId, kText);
        setColour (juce::TextButton::textColourOnId, kAmber);
        setColour (juce::ToggleButton::textColourId, kText);
        setColour (juce::ToggleButton::tickColourId, kTeal);
        setColour (juce::Slider::textBoxTextColourId, kText);
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    }

    static void setKnobAccent (juce::Slider& slider, juce::Colour c)
    {
        slider.getProperties().set ("tnAccent", (int) c.getARGB());
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                           float sliderPos, float startAngle, float endAngle,
                           juce::Slider& slider) override
    {
        const bool enabled = slider.isEnabled();
        const auto bounds = juce::Rectangle<float> ((float) x, (float) y, (float) width, (float) height).reduced (5.0f);
        const float radius = std::min (bounds.getWidth(), bounds.getHeight()) * 0.5f;
        const auto centre = bounds.getCentre();
        const float angle = startAngle + sliderPos * (endAngle - startAngle);

        juce::Colour accent = kAmber;
        if (slider.getProperties().contains ("tnAccent"))
            accent = juce::Colour ((juce::uint32) (int) slider.getProperties()["tnAccent"]);

        juce::Path bgArc;
        bgArc.addCentredArc (centre.x, centre.y, radius - 3.0f, radius - 3.0f, 0.0f, startAngle, endAngle, true);
        g.setColour (kPanelEdge.withAlpha (enabled ? 1.0f : 0.35f));
        g.strokePath (bgArc, juce::PathStrokeType (4.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        juce::Path valArc;
        valArc.addCentredArc (centre.x, centre.y, radius - 3.0f, radius - 3.0f, 0.0f, startAngle, angle, true);
        g.setColour (accent.withAlpha (enabled ? 0.95f : 0.22f));
        g.strokePath (valArc, juce::PathStrokeType (4.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        const float innerR = radius * 0.72f;
        g.setColour (juce::Colour (0xff202633).withAlpha (enabled ? 1.0f : 0.45f));
        g.fillEllipse (centre.x - innerR, centre.y - innerR, innerR * 2.0f, innerR * 2.0f);
        g.setColour (kPanelEdge.brighter (0.15f).withAlpha (enabled ? 0.9f : 0.3f));
        g.drawEllipse (centre.x - innerR, centre.y - innerR, innerR * 2.0f, innerR * 2.0f, 1.2f);

        juce::Path pointer;
        pointer.addRoundedRectangle (-1.8f, -innerR + 3.5f, 3.6f, innerR * 0.48f, 1.5f);
        g.setColour (enabled ? accent : kMuted.withAlpha (0.35f));
        g.fillPath (pointer, juce::AffineTransform::rotation (angle).translated (centre.x, centre.y));
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& button,
                               const juce::Colour& backgroundColour,
                               bool shouldDrawButtonAsHighlighted,
                               bool shouldDrawButtonAsDown) override
    {
        auto bounds = button.getLocalBounds().toFloat().reduced (0.5f);
        auto base = backgroundColour;
        if (shouldDrawButtonAsDown) base = base.brighter (0.15f);
        else if (shouldDrawButtonAsHighlighted) base = base.brighter (0.08f);

        g.setColour (base);
        g.fillRoundedRectangle (bounds, 5.0f);
        g.setColour (button.getToggleState() ? kAmber.withAlpha (0.65f) : kPanelEdge);
        g.drawRoundedRectangle (bounds, 5.0f, 1.0f);
    }
};

} // namespace tnui
