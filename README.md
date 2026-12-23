# Squish

Read semantic-tree books at arbitrary lengths while keeping your exact place in the book.

Squish renders any book preprocessed into a multi-resolution semantic tree (`book → part → chapter → episode → block`) and lets you smoothly expand or compress the reading length—from a 100-word overview up to the full text—while keeping your reading anchor locked on the exact passage in front of you.

## Features

- **Arbitrary-length reading:** Smooth logarithmic length slider, `-`/`+` zoom steps, and quick presets (`500`, `2.5k`, `10k`, `35k`, `Full`).
- **Location-preserving zoom:** Tracks your canonical word position as you scroll and re-anchors the viewport onto the corresponding passage whenever you expand or compress.
- **In-place local expansion:** Click any compressed passage (or press `Space`) to expand just that passage without shifting the global length.
- **Topic-weighted squishing:** Type focus terms (`/`) to prioritize matching passages when allocating the word budget.
- **Native Omarchy integration:** Follows your Omarchy theme (light/dark), Hyprland corner radius, and language live.

## Keyboard Shortcuts

| Key | Action |
| :--- | :--- |
| `+` / `=` / `]` | Expand book length (keep place) |
| `-` / `[` | Compress book length (keep place) |
| `1` – `5` | Jump to length preset (`500`, `2.5k`, `10k`, `35k`, `Full`) |
| `J` / `Down` | Move reading anchor down |
| `K` / `Up` | Move reading anchor up |
| `Space` | Expand current passage in place |
| `Backspace` | Collapse current passage |
| `R` | Reset local passage overrides |
| `T` | Toggle chapters sidebar |
| `/` | Focus topic filter |
| `O` | Open semantic tree JSON file |
| `?` | Show or hide keyboard shortcuts |
| `Q` | Quit |

## Build & Test

```bash
./bin/build
./bin/test
cmake --install build --prefix ~/.local
```

Launch with any semantic tree JSON file:

```bash
squish /path/to/book_tree.json
```
