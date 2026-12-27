# Adding things to the desktop app

This page says where the code is and how to add the usual things. Paths starting with `window/` are in `qt_player/src/`.

## Where things are

| What | Where |
| --- | --- |
| The main window's class | `qt_player/include/dusktune/player_window.hpp`, with one group of functions per file |
| Start, exit, shortcuts, the update tick | `qt_player/src/player_window.cpp` |
| The list of pages | `window/pages.cpp` |
| The pages | `window/`, one file per topic, such as `tracks_page.cpp` or `podcasts.cpp` |
| Settings page | `window/settings_page.cpp` |
| Loading and saving settings | `window/settings_storage.cpp` |
| Now Playing | `window/now_playing.cpp`, its lyrics in `window/lyrics.cpp` |
| Player bar and sidebar | `window/player_bar.cpp`, `window/sidebar.cpp` |
| Icons and theme | `window/appearance.cpp`, `qt_player/src/theme.cpp` |
| Tray menu and media keys | `window/windows_integration.cpp` |
| Right-click menus of songs and lists | `window/track_menus.cpp` |
| Small helpers for several `window/` files | `window/window_parts.hpp` |
| Widgets and dialogs of their own | `qt_player/src/widgets/`, `qt_player/src/dialogs/` |
| Audio engine, queue, translations | `common/src/` |

## Add a page

1. In `player_window.hpp`, add a value at the end of `enum class Page`, before `Count`.
2. In the same file, declare a function such as `QWidget* buildNotesTab();`.
3. In `window/pages.cpp`, add a line to `kPages`. Its place there is its place in the sidebar.
4. Write the function in a new file in `window/`. See "Add a source file" below.

The sidebar button, icon, title and Visible Tabs switch come from that line. The build stops if the line is missing.

Go to a page from code with `showPage(Page::Notes)`.

Keep the order of `Page`, and don't change `CanHide` on the existing pages. Saved settings depend on both.

## Add a settings card

1. In `player_window.hpp`, declare `void addNotesSettings(QVBoxLayout* page);` beside the other cards.
2. In `window/settings_page.cpp`, call it from `buildSettingsTab`. The cards show in the order of the calls.
3. Write the function in the same file:

```cpp
void PlayerWindow::addNotesSettings(QVBoxLayout* page)
{
    SettingsCard notes = AddSettingsSection(page, tr("Notes"));
    addSavedSwitch(notes, tr("Show notes"), "showNotes", m_showNotes);
    AddSettingsFooter(page, tr("Notes show under the lyrics."));
}
```

`AddSettingsRow` with `MakeSettingsRow` adds a row with any control. `addChevronRow` adds a row that opens something.

## Add a saved setting

For a switch:

1. Add a member to `player_window.hpp`, such as `bool m_showNotes = false;`. The value there is the default.
2. Call `addSavedSwitch` in the card, as above. That adds the row, and loads and saves the setting.

If something must happen when it changes, pass a function as the last argument. "Fade Out Sleep Timer" does this. The function also runs at start if the saved value isn't the default.

For a number, a choice or a text, read and write it beside its control:

```cpp
auto* size = new QComboBox();
size->addItems({tr("Small"), tr("Large")});
size->setCurrentIndex(qBound(0, AppSettings().value("notesSize", 0).toInt(), 1));
connect(size, &QComboBox::currentIndexChanged, this, [](int index) { AppSettings().setValue("notesSize", index); });
AddSettingsRow(notes, MakeSettingsRow(tr("Text size"), size));
```

`AppSettings()` is declared in `common/include/dusktune/app_info.hpp`. It opens `Dusktune.ini`.

Settings that affect each other stay as code in `loadSettings` and `saveSettings`. Crossfade and the equalizer are examples. The order in `loadSettings` matters there.

Never rename a key that has been released. People would lose that setting.

## Add a part to Now Playing

`buildNowPlayingPage` in `window/now_playing.cpp` puts these parts together:

- `addNowPlayingTop`: the back button, "Playing from" and the small buttons on the right
- `buildNowPlayingSong`: the cover, title, artist, heart and format line
- `buildLyricsPanel`, in `window/lyrics.cpp`
- `addNowPlayingDock`: the seek bar, volume, play buttons, A–B and Up Next

To add a button:

1. Add its member to `player_window.hpp`.
2. Make it in one of those functions, with `MakeIconButton`.
3. Give it its icon in `refreshIcons` in `window/appearance.cpp`. This page is always dark, so use the `np...` colours there.
4. If it depends on the song, update it in `updateNowPlayingUi`.

The right side of the top row has room for five visible buttons. For more, raise both `setFixedWidth` calls in `addNowPlayingTop`.

For a larger part, write a function that returns a widget. Call it from `buildNowPlayingPage`.

## Add a tray action

Add a `menu->addAction(...)` line in `setupWindowsIntegration` in `window/windows_integration.cpp`.

## Add a text

1. Write it in English inside `tr("...")`.
2. Add the same English text and its translation to every file in `resources/i18n/`.
3. Run `python scripts/i18n_check.py`. It should report nothing missing, unused or mismatched.

Texts are looked up by the English words. If you change the English, change it in those files too.

## Add a source file

1. Add the `.cpp` to the list in `CMakeLists.txt`.
2. If its header has `Q_OBJECT`, add the header to the second list there.
3. A new `window/` file gets its own group of functions in `player_window.hpp`.

## Check it

Build without warnings and run `scripts/i18n_check.py`. The README explains how to save pictures of the pages without clicking through them.
