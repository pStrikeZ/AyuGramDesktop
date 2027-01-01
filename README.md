# AyuGram (pStrikeZ Mod)

![AyuGram Logo](.github/AyuGram.png) ![AyuChan](.github/AyuChan.png)

A personal fork of [AyuGram Desktop](https://github.com/AyuGram/AyuGramDesktop) with additional quality-of-life features and a Linux-based cross-compilation pipeline for Windows (x64 & ARM64) and Linux Flatpak.

## Features

### pStrikeZ Mod Additions

- **Account Relay** (`AyuGram Preferences -> pStrikeZ Mod -> Account Relay`)
  - Decentralized multi-account relay across all supergroups (including channel comment sections) and signed broadcast channels — no fixed main/alt binding required, with an `Excluded Accounts` picker to opt out specific logged-in accounts.
  - Relays text, media, stickers, GIFs, voice/video notes, albums, edits, deletes, reactions (with optimistic sender-account avatars), bot inline callback buttons (such as anonymous-admin `Prove Identity`), sender-account read receipts (`✓✓` and `Seen by` participants), and typing suppression.
  - Unified persistent Send-As switcher merges all eligible logged-in accounts (preserving individual avatars/names for multiple anonymous admins and filtering alt channels by real server-side Premium), shows `Join Group` / `Apply to Join Group` with confirmation dialogs for joinable unjoined accounts (hiding non-joinable accounts in private groups), opens directly from the bottom join button when no account has joined, and adapts the compose placeholder (`Relay a message...` / `Relay anonymously...`).
  - Configurable `Right-Align Relayed Messages` toggle, a linked `Show Sender Name in Bubble` toggle, and an `Aggregate Replies Across Accounts (Joined Channels)` toggle that merges replies from other accounts' `Replies` chats for channels joined by the current account.
- **Scheduled Read** (`AyuGram Preferences -> pStrikeZ Mod -> Scheduled Read`)
  - Per-account multi-rule automatic mark-as-read scheduler supporting fixed intervals, weekly schedules with multiple `HH:mm` timestamps per day, and on-startup triggers.
  - Configurable scope (all chats or selected folders, optional archived chats), automatically skips when Ghost Mode is active, and handles weak networks cleanly (tracks actual MTP connection time, waits for dialogs/folders/archive readiness, and retries if unread badges remain).
- **FixEmbed Plus** (`AyuGram Preferences -> pStrikeZ Mod -> FixEmbed Plus`)
  - Opens X / Twitter and Bluesky links via FxEmbed Instant View with customizable `i.` instance domains (defaults: `i.fixupx.com` / `i.fxbsky.app`), optional 2-letter translation target language suffix, automatic `t.co` short-link resolution, and an explicit Instant View button on link previews.
  - On Instant View or `t.co` resolution failure, prompts with `Retry` / `Open Source` instead of auto-opening the browser, avoiding timeline pollution.
- **Compose Bar Layout** (`AyuGram Preferences -> pStrikeZ Mod -> Compose Bar Layout`)
  - Drag-to-reorder compose bar buttons across Left, Right, and Hidden zones (Attach, Send As, Emoji/Stickers/GIF, Send, Voice/Round Video, Bot Commands, Scheduled, Silent, Auto-Delete, Send Gift), with optional `Hide Send Button When Input Is Empty` and `Show Send As in Send Button When Empty` toggles (merging Send As into the Send slot when empty, plus a right-click `Send As` entry on the Send button) and one-click reset.
- **Collapsed Chat Top Bar Menu** (`AyuGram Preferences -> pStrikeZ Mod`)
  - Optional toggle to collapse all chat top bar action buttons into the three-dot menu, organized into semantic submenus (Navigation & Info, Manage & Tools, Create & Posts, Cleanup & Actions).
- **Custom Font Files with Ordered Fallback, Roles & VF Weight Control** (`AyuGram Preferences -> pStrikeZ Mod -> Custom Font Files`)
  - Loads local `.ttf` / `.otf` / `.ttc` / `.otc` font files directly into Qt's font database (with non-native system fonts browser and multi-line path paste, bypassing Windows registry/codepage lookup issues), uses the first font as the primary UI font with subsequent fonts as ordered glyph fallbacks, and supports per-file `Regular` / `Bold` roles (`Both`, `Regular Only`, `Bold Only`), per-file `Synthetic Bold`, and explicit Variable Font `wght` axis overrides.
- **Per-Account & Archived Chats Unread Indicators Toggle**
  - Right-click any logged-in account or the main-menu `Archived Chats` button to independently hide/show unread badges and counters.
- **Shared Regex Filter Admin Bypass**
  - Option in Filters (`Ignore Shared Filters (Can Delete)`) to skip shared regex rules in chats where you have delete-message permissions without affecting blocked-user hiding or per-dialog rules.
- **GitHub Releases Auto-Updater & Windows In-Place Self-Update** (`Settings -> Advanced -> Version and updates`)
  - Replaces the native updater with a build-commit-timestamp check against `pStrikeZ/AyuGramDesktop` GitHub Releases (using Telegram's configured proxy and ETag caching).
  - On Windows (writable install directory), downloads the platform `.zip` in the background with live progress in the native chat-list update banner, verifies its GitHub SHA-256 digest, swaps binaries in place with automatic rollback on failure when clicked, and relaunches seamlessly. On Linux Flatpak, shows the native banner with a `flatpak update` prompt.
- **Cleaner Main Drawer**
  - Moved `Money` and `News` into Settings (without `NEW` badges).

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

Prebuilt packages for **Windows (x64)**, **Windows (ARM64)**, and **Linux (x64 Flatpak & `.tar.xz`)** are built via GitHub Actions — grab them directly from the [Actions](https://github.com/pStrikeZ/AyuGramDesktop/actions) artifacts or [Releases](https://github.com/pStrikeZ/AyuGramDesktop/releases) page.

### Linux Flatpak Repository (`flatpak update`)

A lightweight Flatpak `extra-data` OSTree repository is published via GitHub Pages (metadata only; the binary archive is downloaded directly from GitHub Releases and SHA-256 verified by Flatpak):

```bash
# User installation (recommended; use `sudo flatpak ... --system` for system-wide install)
flatpak remote-add --user --if-not-exists --no-gpg-verify ayugram-mod https://pstrikez.github.io/AyuGramDesktop/flatpak/ayugram.flatpakrepo
flatpak install --user ayugram-mod com.ayugram.desktop

# Update to the latest release
flatpak update --user com.ayugram.desktop
```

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
