// Renders the app icon with AppleUIKit: a colour pass on the left and a white
// silhouette of the same continuous-corner tile on the right, both on black.
// It captures its own window to mg75-pro-icon-capture.png and exits;
// tools/export_icon.ps1 turns the capture into assets/mg75-pro.ico and
// assets/icon.png (./dev.ps1 -Task icon). Same approach as rode-mic's composer.
#include "aui.h"

using namespace aui;

namespace {

constexpr CGFloat tileSize = 352;
constexpr CGFloat passWidth = 400;
constexpr RoundedRectangle tile{76, RoundedCornerStyle::Continuous};
constexpr RoundedRectangle capBase{52, RoundedCornerStyle::Continuous};
constexpr RoundedRectangle capTop{38, RoundedCornerStyle::Continuous};

// A blue keycap with a white bolt: a key that fires fast.
void iconTile() {
    ZStack([] {
        tile.fill(LinearGradient(Color{0.20f, 0.21f, 0.24f}, Color{0.06f, 0.06f, 0.08f}, UnitPoint::Top,
            UnitPoint::Bottom));
        tile.strokeBorder(Color::White.withOpacity(0.10f), 2);
        // The sides of the cap, then its top face, a little higher.
        capBase
            .fill(LinearGradient(Color{0.05f, 0.40f, 0.90f}, Color{0.02f, 0.17f, 0.52f}, UnitPoint::Top,
                UnitPoint::Bottom))
            .frame({.width = 256, .height = 256})
            .shadow(Color::Black.withOpacity(0.50f), 18, 0, 10);
        capTop
            .fill(LinearGradient(Color{0.36f, 0.74f, 1.00f}, Color{0.06f, 0.46f, 0.98f}, UnitPoint::Top,
                UnitPoint::Bottom))
            .frame({.width = 200, .height = 200})
            .offset(0, -14);
        capTop
            .strokeBorder(Color::White.withOpacity(0.28f), 2)
            .frame({.width = 200, .height = 200})
            .offset(0, -14);
        Image({.systemName = "bolt.fill"})
            .font(Font::system(124, Font::Weight::Semibold))
            .foregroundStyle(Color::White)
            .shadow(Color::Black.withOpacity(0.25f), 6, 0, 3)
            .offset(0, -14);
    }).frame({.width = tileSize, .height = tileSize});
}

struct IconComposer : App<IconComposer> {
    void body() {
        WindowGroup("mg75-pro icon composer", [] {
            HStack({.spacing = 0}, [] {
                ZStack([] { iconTile(); }).frame({.width = passWidth});
                // The silhouette pass: the export takes the icon's alpha from it.
                tile.fill(Color::White)
                    .frame({.width = tileSize, .height = tileSize})
                    .frame({.width = passWidth});
            })
                .frame({.maxWidth = infinity, .maxHeight = infinity})
                .background(Color::Black)
                .ignoresSafeArea()
                .onAppear([] {
                    DispatchQueue::main.asyncAfter(DispatchTime::now() + 0.5,
                        [] { WindowDiagnostics::capture("mg75-pro-icon-capture.png"); });
                    DispatchQueue::main.asyncAfter(DispatchTime::now() + 1.5, [] { NSApplication::terminate(); });
                });
        })
            .defaultSize(2 * passWidth, 408)
            .windowStyle(WindowStyle::HiddenTitleBar)
            .preferredColorScheme(ColorScheme::Dark);
    }
};

} // namespace

int main() {
    return IconComposer::main();
}
