#pragma once

#include "aui.h"
#include "guide.h"

namespace mg75::ui {

struct GuideLink {
    aui::Binding<Topic> topic;
    aui::Binding<GuideTarget> target;
    aui::Binding<aui::NavigationSplitViewVisibility> columns;

    bool shown() const { return columns.get() != aui::NavigationSplitViewVisibility::DetailOnly; }

    void open(Doc doc) const {
        topic.set(topicOf(doc));
        target.set({doc, target.get().nonce + 1});
        if (!shown())
            columns.set(aui::NavigationSplitViewVisibility::All);
    }

    bool operator==(const GuideLink&) const = default;
};

inline void infoButton(const GuideLink& guide, Doc doc) {
    using namespace aui;
    const auto current = guide.target.get();
    const bool active = guide.shown() && current.nonce > 0 && current.doc == doc;
    Button([guide, doc] { guide.open(doc); }, [active] {
        Image({.systemName = active ? Str("info.circle.fill") : Str("info.circle")});
    })
        .buttonStyle(PrimitiveButtonStyle::Borderless)
        .foregroundStyle(active ? ShapeStyle(Color::Accent) : ShapeStyle::Secondary);
}

namespace detail {

inline void articlePart(const char* heading, const char* text) {
    using namespace aui;
    if (!text)
        return;
    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 3}, [&] {
        Text(heading).font(Font::Caption).bold().foregroundStyle(ShapeStyle::Secondary);
        Text(text);
    });
}

inline void article(const Article& entry, bool highlighted) {
    using namespace aui;
    VStack({.alignment = HorizontalAlignment::Leading, .spacing = 10}, [&] {
        Text(entry.title).font(Font::Title3).bold();
        Text(entry.what);
        articlePart("HOW IT WORKS", entry.how);
        articlePart("RANGE AND LIMITS", entry.limits);
        articlePart("TIP", entry.tip);
    })
        .padding(14)
        .frame({.maxWidth = infinity, .alignment = Alignment::Leading})
        .background(highlighted ? ShapeStyle(Color::Accent.withOpacity(0.14)) : ShapeStyle::Quinary,
            RoundedRectangle{.cornerRadius = 10});
}

} // namespace detail

struct GuideSidebar {
    struct Props {
        GuideLink guide;
        bool operator==(const Props&) const = default;
    } props;

    void body() {
        using namespace aui;
        const auto topic = props.guide.topic.get();
        const auto target = props.guide.target.get();
        const auto& info = topicInfo(topic);
        VStack({.alignment = HorizontalAlignment::Leading, .spacing = 0}, [&] {
            Picker("Topic", props.guide.topic, [] {
                for (const auto& entry : topics())
                    Label(entry.name, {.systemImage = entry.symbol}).tag(entry.topic);
            })
                .pickerStyle(PickerStyle::Menu)
                .labelsHidden()
                .frame({.maxWidth = infinity, .alignment = Alignment::Leading})
                .padding(EdgeInsets{.top = 8, .leading = 12, .bottom = 8, .trailing = 12});
            Divider().padding(Edge::Set::Horizontal, 12);
            ScrollViewReader([&](ScrollViewProxy proxy) {
                ScrollView([&] {
                    LazyVStack({.alignment = HorizontalAlignment::Leading, .spacing = 12}, [&] {
                        ForEach(info.articles, &Article::id, [&](const Article& entry) {
                            detail::article(entry, target.nonce > 0 && entry.doc == target.doc);
                        });
                    }).padding(EdgeInsets{.top = 12, .leading = 12, .bottom = 16, .trailing = 12});
                })
                    .onChange(topic, [proxy, topic, target] {
                        const bool targeted = target.nonce > 0 && topicOf(target.doc) == topic;
                        proxy.scrollTo(targeted ? int(target.doc) : topicInfo(topic).articles.front().id,
                            UnitPoint::Top);
                    })
                    .onChange(target, [proxy](const GuideTarget&, const GuideTarget& now) {
                        proxy.scrollTo(int(now.doc), UnitPoint::Top);
                    });
            });
        });
    }
};

} // namespace mg75::ui
