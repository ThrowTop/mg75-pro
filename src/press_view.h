#pragma once

#include "app_model.h"
#include "aui.h"
#include "keymap.h"

#include <algorithm>
#include <array>
#include <format>
#include <memory>

namespace mg75::ui {

// Colours: each key has its own while it is down normally; orange and purple mean the same on both.
inline aui::Color traceKeyColor(int side) { return side == 0 ? aui::Color::Green : aui::Color::Cyan; }

inline aui::Color traceColor(const TraceSample& s, int side, bool pair) {
    using aui::Color;
    const auto f = s.flags[side];
    const bool pressed = f & TraceSample::Pressed;
    if (pair) {
        const bool output = f & TraceSample::Output;
        const bool bothOut = output && (s.flags[1 - side] & TraceSample::Output);
        if (pressed != output || bothOut)
            return Color::Purple;
    }
    if (!pressed)
        return traceKeyColor(side).withOpacity(0.35);
    return (f & TraceSample::Intent) ? Color::Orange : traceKeyColor(side);
}

// Newest change of direction, e.g. "A → D  4.1 ms overlap".
struct PressSwitchView {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        const auto t = props.model->pressTrace();
        const auto s = t->pair() ? t->lastSwitch() : std::nullopt;
        if (!s)
            return;
        Text(std::format("{} → {}  {:.1f} ms {}", keymap[t->keys[s->from]].label, keymap[t->keys[1 - s->from]].label,
                 s->ms, s->overlap ? "overlap" : "gap"))
            .font(Font::Callout)
            .monospacedDigit()
            .lineLimit(1)
            .foregroundStyle(s->overlap ? ShapeStyle(Color::Purple) : ShapeStyle::Secondary);
    }
};

// Depth over time (deeper = lower) with the focused key's draft settings across it, and one lane per
// key with what the PC received.
struct PressGraphView {
    struct Props {
        Mg75Model* model = nullptr;
        bool operator==(const Props&) const = default;
    } props;

    static constexpr float height = 150, laneH = 9, gutter = 38, maxMm = 3.5f;

    static float yOf(double mm) { return height * std::clamp(float(mm) / maxMm, 0.0f, 1.0f); }

    void body() {
        using namespace aui;
        Mg75Model* m = props.model;
        const auto trace = m->pressTrace();
        const double window = Mg75Model::traceWindowsMs[std::clamp(m->traceWindowIdx.get(), 0, 3)];
        const double act = m->fieldValue(NumField::ActDepth);
        const bool intentOn = m->intentEnabled.get();
        const double intent = m->fieldValue(NumField::IntentDMin);
        const double topDz = m->fieldValue(NumField::TopDz), botDz = m->fieldValue(NumField::BotDz);

        VStack({.alignment = HorizontalAlignment::Leading, .spacing = 5}, [&] {
            HStack({.alignment = VerticalAlignment::Top, .spacing = 6}, [&] {
                VStack({.alignment = HorizontalAlignment::Trailing, .spacing = 0}, [] {
                    axisLabel("0 mm");
                    Spacer();
                    axisLabel("3.5");
                }).frame({.width = gutter, .height = height});

                ZStack({.alignment = Alignment::TopLeading}, [&] {
                    Canvas([trace, window, act, intent, intentOn, topDz, botDz](GraphicsContext& ctx, CGSize sz) {
                        drawDepth(ctx, sz, *trace, window, act, intentOn ? intent : -1, topDz, botDz);
                    }).frame({.minWidth = 0, .maxWidth = infinity, .minHeight = height, .maxHeight = height});
                    lineLabel(std::format("Actuation {:.2f}", act), act, Color::White.withOpacity(0.75));
                    if (intentOn)
                        lineLabel(std::format("Intent {:.2f}", intent), intent, Color::Orange);
                    if (trace->samples.empty()) {
                        Text(m->liveRunning.get() ? "Press the focused key" : "Start Live to record presses")
                            .font(Font::Callout)
                            .foregroundStyle(ShapeStyle::Secondary)
                            .frame({.minWidth = 0, .maxWidth = infinity, .minHeight = height, .maxHeight = height});
                    }
                })
                    .background(Color(0.09, 0.10, 0.12), RoundedRectangle{6})
                    .clipShape(RoundedRectangle{6});
            });
            for (int side = 0; side < (trace->pair() ? 2 : 1); ++side) {
                HStack({.spacing = 6}, [&] {
                    HStack([&] {
                        Spacer();
                        axisLabel(trace->keys[side] >= 0 ? keymap[trace->keys[side]].label : "");
                    }).frame({.width = gutter});
                    Canvas([trace, window, side](GraphicsContext& ctx, CGSize sz) { drawLane(ctx, sz, *trace, window, side); })
                        .frame({.minWidth = 0, .maxWidth = infinity, .minHeight = laneH, .maxHeight = laneH});
                });
            }
        });
    }

private:
    static void axisLabel(const char* text) {
        using namespace aui;
        Text(text).font(Font::Caption).lineLimit(1).foregroundStyle(ShapeStyle::Secondary);
    }

    static void lineLabel(const std::string& text, double mm, aui::Color color) {
        using namespace aui;
        const float y = yOf(mm);
        Text(text)
            .font(Font::system(9.0, Font::Weight::Medium))
            .monospacedDigit()
            .foregroundStyle(color)
            .offset(5, y > height - 16 ? y - 13 : y + 1);
    }

    static void drawDepth(aui::GraphicsContext& ctx, aui::CGSize sz, const TraceSnapshot& tr, double window, double act,
        double intent, double topDz, double botDz) {
        using namespace aui;
        const float w = sz.width;
        const auto band = [&](float y0, float y1) {
            ctx.fill(Path::rect({{0, y0}, {w, y1 - y0}}), Color::White.withOpacity(0.05));
        };
        band(0, yOf(topDz));
        band(yOf(maxMm - botDz), height);

        const double from = tr.now - window;
        const auto xOf = [&](double t) { return float((t - from) / window) * w; };
        for (const double b : tr.breaks)
            if (b > from)
                ctx.fill(Path::rect({{xOf(b), 0}, {1, height}}), Color::White.withOpacity(0.10));

        ctx.fill(Path::rect({{0, yOf(act) - 0.5f}, {w, 1}}), Color::White.withOpacity(0.55));
        if (intent >= 0)
            ctx.fill(Path::rect({{0, yOf(intent) - 0.5f}, {w, 1}}), Color::Orange.withOpacity(0.70));

        const auto& all = tr.samples;
        std::size_t first = 0;
        while (first + 1 < all.size() && all[first + 1].t < from)
            ++first;
        for (int side = tr.pair() ? 1 : 0; side >= 0; --side) {
            std::size_t i = first;
            while (i + 1 < all.size()) {
                // One stroke per run of one colour; the segment takes the colour of its later sample.
                const Color color = traceColor(all[i + 1], side, tr.pair());
                const auto point = [&](std::size_t n) {
                    return CGPoint{xOf(all[n].t), std::clamp(yOf(all[n].depthUm[side] / 1000.0), 1.0f, height - 1.0f)};
                };
                Path run;
                run.move(point(i));
                float lastX = point(i).x;
                for (++i;; ++i) {
                    const bool end = i + 1 >= all.size() || !(traceColor(all[i + 1], side, tr.pair()) == color);
                    const auto p = point(i);
                    if (end || p.x - lastX >= 0.75f) {
                        run.addLine(p);
                        lastX = p.x;
                    }
                    if (end)
                        break;
                }
                ctx.stroke(run, color, StrokeStyle{.lineWidth = 2, .lineCap = CGLineCap::Round, .lineJoin = CGLineJoin::Round});
            }
        }
    }

    static void drawLane(aui::GraphicsContext& ctx, aui::CGSize sz, const TraceSnapshot& tr, double window, int side) {
        using namespace aui;
        ctx.fill(Path::rect({{0, 0}, sz}), Color::White.withOpacity(0.06));
        const double from = tr.now - window;
        const auto bar = [&](double t0, double t1, Color c) {
            const float x0 = std::max(0.0f, float((t0 - from) / window) * sz.width);
            const float x1 = float((t1 - from) / window) * sz.width;
            if (x1 > 0)
                ctx.fill(Path::rect({{x0, 0}, {std::max(1.0f, x1 - x0), sz.height}}), c);
        };
        if (!tr.pair()) { // the firmware's own state: also right for a remapped key
            for (std::size_t i = 0; i + 1 < tr.samples.size(); ++i)
                if (tr.samples[i].flags[0] & TraceSample::Pressed)
                    bar(tr.samples[i].t, tr.samples[i + 1].t, traceColor(tr.samples[i], 0, false));
            return;
        }
        std::array<bool, 2> down{};
        double since = 0;
        const auto span = [&](double until) {
            if (down[side])
                bar(since, until, down[1 - side] ? Color::Purple : traceKeyColor(side));
            since = until;
        };
        for (const auto& e : tr.events) {
            span(e.t);
            down[e.side] = e.down;
        }
        span(tr.now);
    }
};

inline void pressGraphLegend(bool pair, const std::array<int, 2>& keys) {
    using namespace aui;
    const auto item = [](Color c, const std::string& text) {
        HStack({.spacing = 4}, [&] {
            Circle().fill(c).frame({.width = 7, .height = 7});
            Text(text).font(Font::Caption).lineLimit(1).foregroundStyle(ShapeStyle::Secondary);
        });
    };
    HStack({.spacing = 12}, [&] {
        for (int side = 0; side < (pair ? 2 : 1); ++side)
            if (keys[side] >= 0)
                item(traceKeyColor(side), std::format("{} down", keymap[keys[side]].label));
        item(Color::Orange, "Fired by velocity");
        if (pair)
            item(Color::Purple, "Held back by SOCD, or both down");
        Spacer();
    });
}

} // namespace mg75::ui
