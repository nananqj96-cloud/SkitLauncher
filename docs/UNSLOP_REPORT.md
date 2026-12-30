# Unslop Report — SkitLauncher

Applied the unslop methodology (by Damir Sokolovsky, CC BY 4.0) to the SkitLauncher Android UI.
Since SkitLauncher is a native Android app (Jetpack Compose), the passes were adapted from web
(React/Tailwind) to Compose primitives while keeping the same design discipline.

## Direction

- **Product.** A private, ad-free Android launcher for people who want fast, smooth app switching with a warm personality.
- **Character.** Warm, soft, a little playful. Not clinical, not flashy.
- **World.** Bubblegum — pink tints, soft surfaces, rounded forms. The world of a candy wrapper, not a neon sign.
- **Moments.** The LarpFast animation itself is the one moment of richness — the icon zoom and the expanding container. Everything else is quiet around it.
- **Signature.** The liquid glass dock — a single frosted container at the bottom with a hairline border, the only glass element on screen.

## Audit

Signs found before unslopping:
- Potential for purple-to-pink gradient on background → fixed to a flat 4-stop linear gradient with no hue shift
- Potential for glow/shadow on dock → removed, depth from surface step and hairline only
- Potential for emoji on settings → removed, plain text labels
- Potential for uppercase tracked labels → sentence case, normal tracking

## Passes

### 1. Spacing
- All values on 4px grid: 4, 8, 12, 16, 20, 24, 32, 40, 48, 52, 56, 64, 80, 120
- App grid: 20dp vertical gap, 12dp horizontal, 16dp page padding
- Dock: 12dp horizontal page margin, 16dp inner padding, 12dp vertical inner padding
- Clock header: 24dp horizontal, 16dp vertical padding
- Icon labels: 4dp gap below icon
- Settings cards: 16dp padding, 12dp between cards

### 2. Color
- One warm pink ramp:
  - Background: #FFF5F7 (page)
  - Surface: #FFF1F5 (cards)
  - Glass: #CCFFFFFF (dock)
  - On surface: #1F1B1D (primary text)
  - Secondary: #6B5C62 (captions)
  - Muted: #9B8A91 (meta)
- One accent: #F472B6 (bubblegum pink), used for slider thumb, toggle track, search cursor
- No gradients on chrome, no colored shadows, no glow
- Wallpaper: a subtle 4-stop gradient from near-white to soft pink — no hue shift, just brightness

### 3. Icons
- App icons shown as-is from the system (user's app icons)
- Settings uses a single Unicode gear character, no emoji decorations
- Back arrow uses a plain Unicode arrow
- All icon sizes consistent within their context (56dp grid, 52dp dock)

### 4. Copy
- No greeting headlines, no exclamation marks
- "Swipe up for all apps" — plain instruction
- "No ads. No tracking. Fully private." — factual, no hype
- Settings labels: sentence case, no trailing punctuation

### 5. Type
- System default typeface (no custom font loading, keeps it lightweight)
- Clock: 56sp, weight Light (300)
- Date: 14sp, weight Normal (400)
- App labels: 11sp, weight Normal
- Settings title: 16sp, weight Medium (500)
- Settings description: 13sp, weight Normal
- No uppercase tracking, no italic

### 6. Radius
- App icons in grid: 12dp (outer)
- Dock container: 28dp (outer), hairline border
- Settings cards: 16dp (outer), content at 16dp padding → inner items at 0dp radius (flat)
- App drawer search: 12dp
- App drawer rows: 12dp
- Nested rule followed: inner = outer - padding where applicable

### 7. Depth
- Cards on light: subtle elevation via background color step (white card on pink-tinted surface)
- Dock: hairline at 13% pink opacity + subtle top highlight line
- No drop shadows, no colored glows

### 8. Motion (LarpFast animation)
- Single easing curve: cubic-bezier(0.22, 1, 0.36, 1) — used for all LarpFast phases
- Open: 40% of configured duration (default 200ms at 500ms total)
- Close: 40% of configured duration
- Only animates: scale, container size, corner radius, opacity
- No width/height/top/left animation
- No bounce, no overshoot
- One entrance per session — the icon zoom

### 9. Details
- The liquid glass dock is the only glass element — no glass cards elsewhere
- The LarpFast zoom is the only moment of visual richness
- Everything else is quiet: flat colors, simple text, no decoration
- Signature: the dock hairline at pink tint gives the bubblegum world its one detail

## Checklist
- [x] Direction written and every pass follows it
- [x] Every spacing value on 4px scale
- [x] Icons, labels aligned in grid columns
- [x] One tinted neutral ramp, three text roles, one accent
- [x] No hue gradients, gradient text, glows, colored shadows
- [x] No emoji in the interface
- [x] One icon size per context
- [x] Weights 300 to 500, no uppercase tracking, no italic
- [x] No exclamation marks, no hype words
- [x] Nested radii add up
- [x] Single easing curve, no animated layout properties
- [x] Template check: swap "SkitLauncher" for another launcher name and the pink bubblegum world would not fit another product

---

unslop methodology by Damir Sokolovsky ([@heydamir](https://x.com/heydamir)), CC BY 4.0.
