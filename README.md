# SkitLauncher

A lightweight Android launcher with a bubblegum theme, liquid glass UI, and LarpFast.

## Features

- **Bubblegum theme** — soft pink palette, tinted neutrals, no gradients or glows
- **Liquid glass dock** — frosted glass container with a hairline border
- **LarpFast** — shows the app icon in a HyperOS-style zoom animation before the app actually opens. Fully parallel: open, close, open another — all at the same time
- **HyperOS-inspired animations** — icon zooms from small to full, container expands to fill, background dims. Uses a single ease-out curve (0.22, 1, 0.36, 1)
- **Customizable duration** — 100ms to 2000ms, with presets at 200/500/1000ms
- **Swipe up** for app drawer with search
- **Rounded corners** throughout, nested radius math
- **No ads, no tracking, no internet permission**

## LarpFast

The signature feature. When you tap an app icon, instead of opening immediately:

1. The app icon appears centered on a dimmed background
2. It zooms in (HyperOS-style) over the configured duration
3. The actual app launches behind the overlay
4. Tap or swipe down to dismiss at any time — the close animation plays before finishing

Multiple apps can be "larping" simultaneously. Each session is independent.

## Build

The GitHub Actions workflow builds both debug and release APKs on every push.

```
./gradlew assembleDebug
```

APK at: `app/build/outputs/apk/debug/app-debug.apk`

## Privacy

- No `INTERNET` permission
- No analytics, no ads, no tracking SDKs
- All data stays on device

## Design

Unslopped following the principles from [unslop](https://github.com/heydamir/unslop) by Damir Sokolovsky. The UI follows:

- 4px spacing grid
- One tinted neutral ramp (warm pink tint)
- One accent color (bubblegum pink), used sparingly
- Single easing curve for all motion
- No gradients, glows, emoji labels, or hype copy
- Nested radius: inner = outer - padding
