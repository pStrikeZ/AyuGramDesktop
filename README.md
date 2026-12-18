# AyuGram (pStrikeZ Mod)

![AyuGram Logo](.github/AyuGram.png) ![AyuChan](.github/AyuChan.png)

A personal fork of [AyuGram Desktop](https://github.com/AyuGram/AyuGramDesktop) with additional quality-of-life features and a Linux-based cross-compilation pipeline for Windows (x64 & ARM64) and Linux Flatpak.

## Features

### pStrikeZ Mod Additions

- **Account Relay** (`AyuGram Preferences -> pStrikeZ Mod -> Account Relay`)
  - Decentralized multi-account relay across all supergroups (including channel comment sections) and signed broadcast channels — no fixed main/alt binding required, with an `Excluded Accounts` picker to opt out specific logged-in accounts.
  - Relays text, media, stickers, GIFs, voice/video notes, albums, edits, deletes, reactions (with optimistic sender-account avatars), bot inline callback buttons (such as anonymous-admin `Prove Identity`), sender-account read receipts (`✓✓` and `Seen by` participants), and typing suppression.
  - Unified persistent Send-As switcher merges all eligible logged-in accounts (preserving individual avatars/names for multiple anonymous admins and filtering alt channels by real server-side Premium), shows `Join Group` / `Apply to Join Group` with confirmation dialogs for joinable unjoined accounts (hiding non-joinable accounts in private groups), opens directly from the bottom join button when no account has joined, and adapts the compose placeholder (`Relay a message...` / `Relay anonymously...`).
  - Configurable `Right-Align Relayed Messages` toggle and a linked `Show Sender Name in Bubble` toggle.
- **Scheduled Read** (`AyuGram Preferences -> pStrikeZ Mod -> Scheduled Read`)
  - Per-account multi-rule automatic mark-as-read scheduler supporting fixed intervals, weekly schedules with multiple `HH:mm` timestamps per day, and on-startup triggers.
  - Configurable scope (all chats or selected folders, optional archived chats), automatically skips when Ghost Mode is active, and houses the manual `Read on Server` action.
- **X / Twitter FixupX Instant View** (`AyuGram Preferences -> pStrikeZ Mod`)
  - Opens `x.com` / `twitter.com` links via `i.fixupx.com` Instant View with an explicit Instant View button on link previews, automatic `getWebPagePreview` crawl wakeup & retry, and a loading toast.
- **Custom Font Files with Ordered Fallback & VF Weight Control** (`AyuGram Preferences -> pStrikeZ Mod -> Custom Font Files`)
  - Loads local `.ttf` / `.otf` / `.ttc` / `.otc` font files directly into Qt's font database (with non-native system fonts browser and multi-line path paste, bypassing Windows registry/codepage lookup issues), uses the first font as the primary UI font with subsequent fonts as ordered glyph fallbacks, and exposes explicit `Regular` / `Bold` weight (`wght` variable axis) overrides for Variable Fonts.
- **Per-Account & Archived Chats Unread Indicators Toggle**
  - Right-click any logged-in account or the main-menu `Archived Chats` button to independently hide/show unread badges and counters.
- **Shared Regex Filter Admin Bypass**
  - Option in Filters (`Ignore Shared Filters (Can Delete)`) to skip shared regex rules in chats where you have delete-message permissions without affecting blocked-user hiding or per-dialog rules.
- **Cleaner Main Drawer**
  - Moved `Money` and `News` into Settings (without `NEW` badges) and moved `Read on Server` into Scheduled Read.

> Looking for an Android adaption of these mods? Check out [Cherrygram (pStrikeZ Mod)](https://github.com/pStrikeZ/Cherrygram)!

### Upstream AyuGram Features

- Full ghost mode (flexible)
- Messages history & anti-recall
- Regex message filters
- Font customization & enhanced appearance
- Streamer mode
- Local Telegram Premium
- Translator

Check out upstream [AyuGram Documentation](https://docs.ayugram.one/desktop/) for more details.

## Downloads

Prebuilt packages for **Windows (x64)**, **Windows (ARM64)**, and **Linux (x64 Flatpak)** are built via GitHub Actions — grab them directly from the [Actions](https://github.com/pStrikeZ/AyuGramDesktop/actions) artifacts or [Releases](https://github.com/pStrikeZ/AyuGramDesktop/releases) page.

> **macOS users:** good luck.

## Building Manually (Cross-Compilation on Linux)

### Windows (x64 / ARM64) on Linux

Cross-compiled on Linux using Docker + `clang-cl` + `lld-link` + `xwin` (no Windows VM or MSVC installation required):

```bash
# 1. Build the Docker image and initialize xwin MSVC CRT + Windows SDK
Telegram/build/docker/win_cross/run.sh --build-image bash Telegram/build/docker/win_cross/init_xwin.sh

# 2. Build native Linux host tools (Qt host tools + codegen)
Telegram/build/docker/win_cross/run.sh python3 Telegram/build/docker/win_cross/build_host_tools.py

# 3. Build Windows third-party dependencies (x64 or arm64)
Telegram/build/docker/win_cross/run.sh python3 Telegram/build/docker/win_cross/prepare_win_cross.py --arch x64

# 4. Build AyuGram.exe (add --lto for ThinLTO release builds)
Telegram/build/docker/win_cross/run.sh bash Telegram/build/docker/win_cross/build_win_cross.sh --arch x64
```

See [Telegram/build/docker/win_cross/README.md](Telegram/build/docker/win_cross/README.md) for full details and cache configuration.

### Linux (x64 Flatpak)

```bash
Telegram/build/flatpak/build_flatpak.sh --build-binary
```

## Credits

### Upstream & Telegram Clients

- [AyuGram Desktop](https://github.com/AyuGram/AyuGramDesktop)
- [Telegram Desktop](https://github.com/telegramdesktop/tdesktop)
- [Kotatogram](https://github.com/kotatogram/kotatogram-desktop)
- [64Gram](https://github.com/TDesktop-x64/tdesktop)
- [Forkgram](https://github.com/forkgram/tdesktop)

### Libraries Used

- [JSON for Modern C++](https://github.com/nlohmann/json)
- [SQLite](https://github.com/sqlite/sqlite)
- [sqlite_orm](https://github.com/fnc12/sqlite_orm)
- [androidx sources](https://github.com/androidx/androidx)

### Icons

- [Solar Icon Set](https://www.figma.com/community/file/1166831539721848736)

### Coding Agents

- [Gemini 4 Neon](https://deepmind.google/models/model-cards/gemini-4-neon/)
