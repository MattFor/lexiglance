# Changelog

## [2.1.0] - 07:40 CET 27-12-2026

### Added

- **Overview -> Health** closes the other running copies of Lexiglance. Each one gets time to end by itself first.
- The language of the interface can also be chosen at the top of the Overview page.
- The Windows installer asks for its language first, with the language of Windows selected. It has all 63 languages of
  the interface; in 11 of them its buttons stay in English.

### Changed

- The settings window moves smoothly: the highlight in the sidebar slides, pages and cards fade, and the wheel glides.
  With less motion in the settings of the system, nothing moves.
- New icons, drawn for Lexiglance and the same on every desktop.
- The Overview page is clearer, and long lists no longer cover the whole height of the screen.

### Fixed

- The popup no longer covers the word when there is little room above and below it. It gets lower instead.
- Linux: the first lookup in a newly opened page of Firefox or Waterfox works.
- Linux: sentences for translations and Anki cards contain the text of links.
- The **Form** line no longer repeats a form that another one already contains.
- The version on the About page and the icons of the setup are visible in dark mode.

## [2.0.1] - 05:24 CET 27-12-2026

### Fixed

- Linux: the AppImage always starts again after an update. Before, the tray icon or the lookups could be gone until the
  next login.

## [2.0.0] - 04:43 CET 27-12-2026

### Added

- The interface, the popup and the messages in 62 more languages. Lexiglance follows the language of the system; the
  Appearance page and the setup choose another one. The translations are made by a language model, and a file beside the
  settings corrects or adds one ([docs/interface.md](docs/interface.md)).
- Any language can be added under **Scanning -> Languages**: from a file that somebody shared, or made there from its
  name and alphabet. It works at once, without a restart ([docs/languages.md](docs/languages.md)).
- An added language can be shared as one `.zip` file, with its OCR and translation models. To install it, drop the file
  on the window. Lexiglance first shows its author, what is in it, what it replaces and where its downloads come from.
- `lexiglancectl language` lists, installs, exports and removes languages.
- OCR models for Cyrillic, Arabic, Devanagari, Thai, Tamil and Telugu can be downloaded for added languages. Arabic
  and Hebrew text is still read in the wrong order.
- German and Polish, with dictionaries, OCR and offline translation. Both are off until they are chosen in the setup, on
  the Scanning page, or by installing a dictionary. English text is left alone.
- German and Polish words are also found when they are typed without their special letters (`schoen`, `ksiazka`).
- Language files can set `spellings`.
- **Translation -> What translates**: sentences can be translated by a language model instead of the small models.
  Lexiglance downloads and runs one of two on this computer: Rikai 0.8B for Japanese, or Hy-MT3 1.8B for six languages.
  In a test on casual Japanese, 8 to 9 % of their translations were wrong, against 22 to 29 % with the small models
  ([docs/translation.md](docs/translation.md)). Any other GGUF file works too.
- The same setting takes a server: Ollama, LM Studio, llama.cpp or an online service with an OpenAI-compatible
  address. The text to translate is sent to that address and nowhere else. The small models step in when it does not
  answer.
- **Scanning -> Own recognition model** reads the screen with another PaddleOCR model
  ([docs/models.md](docs/models.md)).
- **Check now** in **Overview -> Updates**.
- The health check says when a language is still translated by an older model, and downloads the better one.

### Changed

- Shorter and plainer texts in the settings window, the setup and the messages.
- Better OCR models for Japanese, Russian and Ukrainian, above all for vertical and outlined text. **Scanning ->
  Download better PaddleOCR models** gets them. The older ones read until then.
- The translation models are kept only when they are the exact files Lexiglance expects.
- An import of settings shows every change to AnkiConnect, audio and the translation server first and in full.
- Exported settings no longer hold the keys of AnkiConnect and of the translation server.
- Problem reports no longer hold the text that was read from the screen or searched for.
- Pronunciations play only when the server sends a real sound file.
- A download stops when it is larger than 2 GB or when the disk has no room for it.
- A language file with a mistake or an unsafe model name shows in the list of languages with the reason.
- The macOS app comes with Pango 1.58.3, which fixes two security problems in Pango.
- The settings and log folders are private to the user account on Linux and macOS. The folders of an earlier version
  are corrected at the next start.

### Fixed

- A new version is found when the settings open, every hour, and soon after a check that failed. Before, a check could
  be six hours away, and the time a computer slept did not count.
- On Linux, the memory of the translation models is free again ten minutes after the last translation. Before,
  Lexiglance kept up to 800 MB of it until it was restarted.
- On Linux without an accessibility bus, Lexiglance no longer stops when the languages or the OCR settings change.
- An automatic update no longer interrupts a running download or the import of a dictionary.
- The download of several dictionaries goes on when Lexiglance restarts in the middle of it.
- Ukrainian words with ґ are also found when they are written with г, in dictionaries imported from this version on.
- A dictionary update or a recommended dictionary can no longer replace a different dictionary.
- On Linux, the first lookup after a while is up to ten times faster, because the disk reads what it needs at once.
- The popup for Russian pronouns and other very common words no longer holds a wall of grammar notes, and opens faster.
- The import of the large Russian dictionary takes about half the time.
- A damaged or hostile dictionary can no longer use up the memory during an import or in the popup, and neither can a
  translation model.
- AnkiConnect and translation servers in the local network are reached when a proxy is set up for the internet.
- On Windows, the settings window refuses a connection to a program of another account, and Tesseract is no longer
  loaded from the current folder.
- The Windows setup installs Microsoft's Visual C++ Redistributable only when it is the exact file Lexiglance expects.
- With OCR, the name and time over a chat message are no longer part of its sentence. They could make the translation of
  Discord messages wrong.
- OCR no longer cuts off the marks at the end of a line, such as 、、、 and dots.
- OCR misreads the end of long lines less often.
- Japanese lookup now combines a separate dakuten with ワ, ヰ, ヱ, ヲ and the kana iteration marks ゝ and ヽ.
- A chat bubble or a line of text that ends in a time keeps its whole sentence.
- The name and time over a German Discord message (12:39 Uhr) are no longer read as part of the message.
- German and other languages in Latin letters are read again beside a dictionary that does not state its language.
- Lexiglance quits at once during a slow translation.
- A translation server that never answers delays one sentence, not each one.
- New translation settings no longer hold up lookups or keep an old translation.
- **Sort automatically** always asks its question. An answer that arrives while the settings window shows a message
  box is no longer held back until the next one.
- Windows and macOS: every quick press of the trigger or the sentence key counts.
- Windows: Lexiglance starts also when another account uses the name of its connection.
- Windows: the Translation page says that no language model runs on the computer while **Run as administrator** is on.
- In Linux terminals such as Xfce Terminal and GNOME Terminal, the word under the pointer is found and marked in lines
  with Japanese, Korean, emoji or tabs. Before, a word further right was taken, or none.

### Security

- **Run as administrator** (Windows) no longer lets other programs of the same user become administrator. It starts a
  copy of Lexiglance in `Program Files` that only administrators can change, and that copy gives up its administrator
  rights as soon as it starts. It loads no library and starts no program from a folder that other programs can change.
- **Run as administrator** is turned off once by this update when an older version turned it on. Health says so, and
  turning it on again takes one Windows prompt. Windows also asks again after each update.
- After an update, the old copy of **Run as administrator** can no longer be started.
- While Lexiglance runs as administrator, other programs are not told what is looked up over a program that also does.
- After an import, only a file that Lexiglance itself put there for the import is deleted.
- While Lexiglance runs as administrator, developer mode is off, and keys typed into a program that runs as
  administrator are not recorded.

## [1.6.3] - 15:23 CET 22-12-2026

### Changed

- The AppImage and the macOS app come with Qt 6.11.3, which fixes security problems in Qt itself.
- ONNX Runtime, the PaddleOCR models and Microsoft's Visual C++ Redistributable are kept only when they are the exact
  files Lexiglance expects.
- An update of the `.deb` or `.rpm` checks the package once more with administrator rights, right before it is
  installed. The password prompt now names `/bin/sh`.

### Fixed

- The update of the `.rpm` works on current Fedora, where rpm refused it for having no signature.
- The title and description of a dictionary show as they are written. Markup in them could load a file from this
  computer or the network.
- The names of themes and files, and error messages, show as they are written too.
- Links in a dictionary open only web pages and searches in Lexiglance.
- After an update of the AppImage, the replaced version no longer stays open and on the disk until you log out.
- A dictionary with more than 30 million entries, or a `.zip` whose files overlap, is refused before the import uses
  much memory.

## [1.6.1] - 04:41 CET 20-12-2026

### Added

- Support for the winget package `MattFor.Lexiglance` (pending review) on Windows 10 and 11. It runs the same setup,
  so Lexiglance still updates itself, and `winget upgrade` starts it again afterwards.
- On Arch Linux, Uninstall removes a copy that pacman installed with pacman.

## [1.6.0] - 21:07 CET 19-12-2026

### Added

- Hyprland: Lexiglance now runs natively on it, so it sees native Wayland windows and not only XWayland ones. GTK and
  Firefox windows are read through accessibility, everything else with OCR, and a selection looks up where you
  selected it. The popup and the highlight are sharp at any scale, show over fullscreen windows and on every monitor,
  and OCR reads at the full resolution of a scaled monitor. It works with `hyprland.lua` (checked on Hyprland 0.57.2)
  and with `hyprland.conf` (checked on Hyprland 0.54.3). Lexiglance adds key binds to Hyprland while it runs. With
  `hyprland.conf` they stay until Hyprland reloads its configuration and do nothing while Lexiglance is not running.
  While the trigger is held, the wheel does not scroll the window underneath, and every notch counts, also before the
  popup shows. Checked with browsers, not yet with a game. [docs/porting.md](docs/porting.md#wayland) has the details.
- KDE Plasma on Wayland: Lexiglance now works over native Wayland windows too, and OCR reads games and other X11
  windows. KDE asks once to share the screen and shows its sharing indicator while the trigger is held and for 2 s after
  the last lookup, so quick presses find it open (`scan.cast_linger_ms` in `config.json` sets this time; 0 closes it
  with the trigger). The keys come through KWin's **Legacy X11 App Support**. KWin keeps Meta + Alt + wheel for
  switching desktops, so use Ctrl + Alt for the wheel. Over native windows the wheel works only with **Scanning ->
  Stop the window underneath from scrolling too**. A press let go of before the first frame shows no popup. Checked on
  Plasma 6.8.4.
- GNOME on Wayland: the trigger, the sentence key and OCR now work over native Wayland windows too. GNOME asks once for
  the keys and once for the screen, and shows its sharing indicator while the trigger is on. Nothing is saved or sent.
  Over native windows a trigger of modifier keys only is a switch: press it to start looking up, press it again to
  stop, and Super + Shift translates the sentence. GNOME keeps Super + wheel for switching workspaces, so to use the
  wheel hold a trigger without Super, or use the switch. **Scanning -> Stop the window underneath from scrolling too**
  is available there. A selection lookup over a native window puts the popup at the wrong place. Checked on GNOME 51.
  GNOME 46 has no global shortcuts, so the trigger does nothing on its Wayland session: choose the Xorg session at
  login. Native windows need PipeWire; the `.deb` recommends it.
- **Scanning -> Ignored windows** keeps the screen sharing closed on GNOME and KDE Plasma while an X11 window it names
  is under the pointer. Native Wayland windows have no class Lexiglance can see, so patterns do not apply to them. On
  GNOME, the pointer stays "over" such a window after it leaves it for a native one, so native windows are read again
  only after the pointer crosses another X11 window.
- Right Shift and Right Ctrl, pressed while the trigger is held, make the looked-up text one character longer or
  shorter, as the wheel does. Every press counts. Lexiglance only watches the keys, so games and chat still get them.
  Choose other keys or none in **Scanning -> Length keys**. Not on GNOME on Wayland.
- Linux (X11): **Scanning -> Try to stop games from scrolling too** makes games that read the wheel before Lexiglance
  can keep it, such as Counter-Strike 2, drop the turn. It is off by default and a best effort: the game sees the
  pointer leave and come back, and misses one scroll of its own after each lookup.
- The health check names the Wayland desktop. It says what is missing on GNOME (the shortcuts, the screen sharing or
  PipeWire) and on KDE Plasma (the KWin setting that keeps keys back, the Meta + Alt wheel binding, the screen sharing
  or a missing menu entry). On Sway and other Wayland desktops it says that over native windows the trigger is not seen
  and the pointer position is out of date, so only X11 applications are looked up.
- The AppImage starts on a system without `libwayland-client`.

### Changed

- The sentence key translates a chat message without its channel tag and the player's name, and the highlight covers
  the message only. Neighbouring chat messages are no longer translated as one sentence.
- Russian and Ukrainian chat read better over a game: a message after a name in Latin letters is read in Cyrillic, so
  `всем`, `б` and `хз` are no longer read as Latin look-alikes. Names, `gg`, `wp` and `awp` stay as they are.
- Short Ukrainian sentences without `і`, `ї`, `є` or `ґ` are translated as Ukrainian, not as Russian. A line half in
  Cyrillic (`gg wp всем`) is translated.
- Japanese sentences that end in `？`, `！` or `…` and Latin words inside Russian or Ukrainian text translate better. A
  long subtitle that goes on past the first area read, at a comma, is translated whole.
- Russian and Ukrainian are translated with one newer model, `opus-mt-tc-big-zle-en` by Helsinki-NLP at the University
  of Helsinki (CC BY 4.0): more accurate, most of all on Ukrainian chat and on game text, and about the same on Russian
  chat. It comes in compact precision only, 371 MB for both languages.
- Japanese is translated with FuguMT by staka (CC BY-SA 4.0), in compact (149 MB) or full precision (315 MB): better on
  speech and subtitles, worse on short chat lines.
- Models from earlier versions keep translating until the new one is downloaded on the Translation page, where the row
  says "Ready (older model)". After that the old model is deleted. They fetch a missing part (about 1 MB) when the
  settings application starts. A model that two languages share is removed only with both selected. About lists the
  models and their licences.
- Language files can name `distinctive_words`, which tell similar languages apart, and the models a new one replaces
  ([docs/languages.md](docs/languages.md)).

### Fixed

- Linux (X11): a game that holds the pointer no longer gets the wheel turns, after the first one or two, while the
  wheel changes the looked-up length. Games built on SDL 3 (such as Counter-Strike 2) and Qt 6 programs still get
  the wheel on X11, unless you turn on **Scanning -> Try to stop games from scrolling too**.
- Linux: every press of the trigger or the sentence key is looked up, however fast the presses come. Before, quick
  presses while the pointer moved could be lost on X11.

## [1.5.0] - 14:50 CET 17-11-2026

### Added

- macOS 13.3 Ventura or later, on Apple silicon and Intel: `Lexiglance-macos.dmg` holds Lexiglance.app, with the daemon,
  `lexiglancectl` and everything they need inside; drag it onto Applications. The trigger is Command + Left Option.
  Lexiglance asks for Input Monitoring, Accessibility and Screen Recording (for OCR), and the health check reports
  which are missing. It is not notarised: the first time, open it, then choose Open Anyway in System Settings ->
  Privacy & Security; macOS may ask for the permissions again after an update.
- **Report a problem** (Overview -> Health, About, the tray menu): describe what happened, look at what the report
  holds, and Lexiglance saves it as a zip among your downloads and opens GitHub's issue form filled in with the key
  facts, to drag the zip into. It holds the versions, the system, how the screen is read, the health report, the
  settings without the AnkiConnect key or other secrets, the dictionaries' names, the end of the logs and, if ticked, a
  picture of the latest popup. Nothing is sent by Lexiglance itself. `lexiglancectl report` makes the same report.
- Developer mode, for working on Lexiglance (About: click the version seven times, or `lexiglance --developer`): a
  Developer page with every lookup traced live (what was read where, through what, and how long reading, looking up,
  translating, drawing and showing took, with medians and 95th percentiles), a capture inspector that shows the boxes
  found and the picture OCR read, scans, lookups, the wheel and health problems simulated through Lexiglance's own
  pipeline, the daemon's log as it is written, an IPC console and a diagnostics export. `lexiglancectl trace` and
  `lexiglancectl debug ...` do the same from a terminal; the daemon refuses all of these while developer mode is off.
  [docs/debugging.md](docs/debugging.md) has the details.
- Recent lookups: the tray menu lists the last ten words looked up on screen, and the Search page the last 30 while
  nothing is typed in it; a click looks one up again. They are kept with the statistics, on this computer only: not
  while counting is off, and forgotten with them. Scripts get them with the daemon's `stats.recent`.
- The tray menu (the menu bar icon on macOS) can turn scanning off in the program you looked something up in last,
  and on again: **Don't scan in** adds its window class to Scanning -> Ignored windows, which offers the same with a
  button, so the class no longer has to be found out by hand. The menu also opens Search, the icon fades while scanning
  is paused, and its tooltip names the trigger.
- Search: **Play**, **Copy** and **Add to Anki** under every entry. Up, Down, Page Up and Page Down scroll the results
  while typing, Escape empties the box, and Watch clipboard stays ticked from one start to the next.
- **Overview -> Settings -> Export** saves every setting in one file, and **Import** on another computer takes them
  over after listing what changes. The dictionaries are not in it.
- Changes to `config.json` made by hand (or synced from another computer) take effect within two seconds, with no
  restart. Lexiglance does not write such a file back, and dictionaries installed only on the other computer keep their
  place in it, so two computers sharing it settle on one file. A file that cannot be read leaves the settings in use as
  they are: the health check's recent problems say why, and the edit is kept as `config.json.broken`.

### Changed

- Words that match the text equally well are listed by how common they are, as your frequency dictionaries rank them:
  行って and 行っちゃった show 行く first, no longer 行う, which JMdict's own order puts first. The frequency dictionary
  that ranks most of them decides; without one, the order stays as it was.
- The daemon answers while a request that waits is under way: a health check, a translation, a note added to Anki or a
  pronunciation played for one program (the settings application, `lexiglancectl`, a script) no longer holds up the
  others, which waited for it for up to a minute. Each program still gets its answers in the order it asked.
- Appearance -> Scale goes from Automatic straight to 0.5x, the smallest scale a popup can still be read at; a smaller
  one typed in, or written in the settings file by hand, becomes 0.5x.
- Dictionaries dropped anywhere on the settings window are imported, not only on the Dictionaries page, which comes
  up to show their progress; a dropped folder of zips imports each of them.
- OCR: moving along a line of game or video text no longer looks for text again every few words: a line read once
  serves wherever the pointer goes along it. On the test page the slowest tenth of popups came after 150 ms and now
  after 20 ms, and the OCR benchmark reads 80.7% of its lines exactly instead of 78.3% (errors 4.5% instead of 5.5%),
  as lines are less often cut at the edge of what was read.
- OCR: a line read surely in the script of a language's own recogniser is not read again by the others: with Russian
  on as well, Japanese lines are read about a fifth sooner.
- Lookups search only the dictionaries of the text's script: Russian text no longer brings up a Japanese dictionary's
  stray entry first (Pixiv's Москва, read もすくわ), nor Greek text Japanese entries for Greek letters, and a lookup
  reads 15 to 80% less of the dictionary files, which makes the first lookups after a long break quicker.
- The first popup after Lexiglance starts is drawn in about half the time, as its fonts are loaded beforehand.
- First-run setup: OCR for games and videos is offered as a choice beside translation. **Continue while it downloads**
  is there from the start, so a slow or missing connection no longer keeps you on the download page for minutes, and
  when downloads fail the page names every one of them, grouped by what went wrong. The sentence to try comes with a
  couple of everyday words, and the page says when the dictionary is still on its way. Closed during the downloads, setup
  opens again where you left it, with your languages still ticked.
- Help has **Run setup again** and **What's new** for everyone, not only in development builds.
- The what's new card reads like the changelog it comes from: headings in proportion, space between the points, and
  links that open.
- The cards over the window (setup, Help, What's new, Report a problem, Uninstall) press their main button with Enter,
  and the keyboard goes back where it was when they close.
- The text throughout the settings window, the health check and the popup's messages is shorter and plainer, with one
  name for each thing and what to do next. On Windows the uninstall card also lists the autostart, the Start menu
  entry, the Installed apps entry and the Run as administrator task it removes.

### Fixed

- First-run setup: the sentence to try is read through accessibility (AT-SPI, UI Automation, macOS Accessibility).
  Pointing at a card over the settings window reached the page under it, so the sentence was not found there, nor by
  screen readers.
- Windows: with Run as administrator on but not in effect, Health no longer tells you to turn it on, which
  contradicted the start-up problem above it.
- Japanese written with emphasis is looked up as the word it is: うまーい, でかーい and やばーい as うまい, でかい and
  やばい, ほんっと as ほんと, すごぉい, かわいぃ and ありがとぅ as すごい, かわいい and ありがとう. The emphasis does
  not count towards how much of the text such a word matches, so a word written as the text is and as long still comes
  first: おーきい shows おー, not 沖.
- Firefox and other browsers: the last words of a paragraph (those less than the longest lookup from its end, often
  all of a short one) are read through accessibility; nothing at all was read there.
- OCR reads the whole of a line whose words the detector boxed apart when one of them has only short letters
  (изменения beside перед выходом?): the line used to stop at that word.
- Importing a dictionary no longer leaves a `.lgd.lock` file beside it in the dictionaries folder, and those earlier
  versions left are removed, as is the half-written file of an import that was killed.
- Linux and macOS: a daemon whose runtime folder is too deep for a socket (a long `LEXIGLANCE_HOME`) removes the
  `lexiglance-<user>-<id>` folder it made for the socket in the temporary folder when it exits.
- `lexiglancectl show` without a text shows a word the dictionaries have, as the daemon allows. Wrong arguments
  (`stats foo`, `status extra`, `import` with nothing to import, `translate --language` without a code) print the
  usage and exit with 2, instead of being ignored or ending without a word; `lexiglancectl --help` exits with 0.
- Uninstalling a copy with a home of its own (`LEXIGLANCE_HOME`) stops only that home's daemon and settings window,
  no longer every Lexiglance program of the user.
- When the settings application cannot reach its daemon, Overview names its own home's daemon, not another copy's.
- macOS: Chrome, Edge and other Chromium browsers have their pages' text read through accessibility, with the
  highlight split line by line; every lookup there used to fall back to OCR. Chromium and Electron apps are asked for
  their text as soon as they come to the front, so the first lookup in an app just started reads it too.
- macOS: after allowing Input Monitoring or Screen Recording, macOS's own Quit & Reopen restarts the daemon too, which
  until then kept running without the permission, so the trigger still did nothing.
- macOS: `lexiglance --claim-entries` says what it set up there, the autostart of the app in the menu bar, rather than
  a menu entry that a Mac does not have.
- Dictionaries: the next queued download no longer starts while one is still being imported, when some other import (a
  local file, the setup wizard) finishes meanwhile.
- A translation model that fails to load is written to the log and to the health report's recent problems, not only
  shown in the popup.
- `lexiglanced --replace` and the health check's Restart stop only the daemon of their own home (`LEXIGLANCE_HOME`).
- Windows: a copy with a home of its own (`LEXIGLANCE_HOME`) runs a daemon of its own, instead of reaching the installed
  copy's.
- Windows: the Translation page shows the compact models' size in full ("115 MB", not "115 ...").
- Windows: the Anki page says pronunciations play through Windows' own player, not ffplay, mpv or mpg123.
- Linux: text in Qt applications' text views (QTextEdit, QTextBrowser) is read through accessibility. It was not found
  there, so only OCR could read it.
- Holding the trigger again over text chosen with the wheel looks it up again. Until it was held somewhere else, no
  popup came there, and the wheel and the sentence key did nothing.
- Quick presses of the sentence key each count when popups are slow to draw too: a translation asked for by an earlier
  press, arriving after a later one, no longer comes back on screen to make the next press turn translation off rather
  than on.
- A pronunciation plays at once while Anki does not answer (a dialog open in it, a sync): it waited up to 20 seconds
  behind the notes being added and the popup's check for notes Anki already has.
- Of pronunciations asked for in a row (playing by themselves as the pointer moves on, the speaker clicked on another
  entry), the last one is heard: an earlier one still downloading no longer plays over it.
- Windows: words in Notepad, dialog boxes and other classic text fields are read directly over the right half of a
  character too. There they went through OCR, slower, and not at all with OCR off or not downloaded.
- Windows: turning Run as administrator on no longer reports "Restart failed" when Windows takes more than 15 seconds
  to start Lexiglance as administrator.
- First-run setup: when nothing of the dictionaries or models could be downloaded (offline, say), their progress bars
  no longer keep moving as if the downloads went on.

## [1.4.1] - 15:47 CET 16-11-2026

### Changed

- After an update the window shows what changed in every version since the one it last showed, the newest at the top,
  on a card that scrolls when that is long. This covers updates that came while the window was closed or in the
  background, and those from a package or an AppImage put in place, where only the last of several updates used to
  be shown, or none.

### Fixed

- Linux: a menu entry changed by hand keeps the changes. Pointing the entry at the copy just installed used to write
  Lexiglance's own entry over it; now only the program it starts changes. An entry Lexiglance wrote and nobody changed
  is still brought up to date.
- Linux: Lexiglance finds its menu entry whatever the file is called and in whichever applications folder it is: one
  made by AppImageLauncher or Gear Lever, one of your own, one that starts it through a wrapper (`env`, `ime-launch`).
  It no longer adds a second entry beside one, points one at the copy installed once the program it starts is gone,
  and the menu option on the Overview page hides it (yours in place) and brings it back.

## [1.3.9] - 14:42 CET 16-11-2026

### Fixed

- Linux: the menu entry is filed under Utilities (Accessories in XFCE) as a dictionary, where it used to open a menu of
  its own under Education. Moving it there by hand did not last: the entry is written again whenever its program path
  stops resolving or the menu option is changed.

## [1.3.8] - 11:38 CEST 10-11-2026

### Added

- Windows: the installer can leave the settings window out (a box on its welcome page, `/NOGUI` for a silent
  install), for the daemon and `lexiglancectl` alone. An update keeps it out.

### Changed

- The sentence key acts on every press, however quickly it is pressed: where a translation was asked for it turns it
  off, anywhere else it translates. A press no longer waits for the one before it, and pressing again translates
  nothing twice.
- A translation nobody is waiting for any more (the wheel turned on, the pointer moved to another sentence) is given
  up, so the one that is wanted comes sooner.

### Fixed

- OCR: with the recognisers of several languages loaded, a line could come back as « .» or spelled in look-alike
  letters of another script (Сохранить as CoxpaHuTb), because the recogniser that did not know its script was the
  surest of what it read.
- OCR: large text, and long lines pointed at near their end, are read whole. A line that runs on past the area that
  was read is read again from further out; sentences in letters of 48 px and more used to lose their beginning.
- Text chosen with the wheel no longer snaps back to the word when the hand on the wheel moves the pointer by a few
  pixels.
- Turns of the wheel where nothing was found are no longer applied to the next popup.

## [1.3.7] - 12:14 CEST 01-11-2026

### Added

- The AppImage carries update information, so AppImageUpdate and similar tools can update it; each release has its
  `.zsync` beside it.

### Changed

- The AppImage is now `Lexiglance-x86_64.AppImage`, spelled as the application is; copies of 1.3.6 and older still
  update to it, and old links still download it.
- Dictionaries import with at most three parser threads: no slower, and with less than half the memory on machines
  with many cores.
- A dictionary file over 128 MB is refused, and the banks being parsed are kept under 128 MB together, so a hostile
  archive fails its import instead of using up the memory.

### Fixed

- A settings file that cannot be read is kept as `config.json.broken` instead of being overwritten with the defaults.
- Settings changed before the settings window has reached the daemon, or while it is away, are no longer lost or
  pushed over the saved ones; **Reset all** waits for them to load.
- Two saves at the same moment no longer corrupt `config.json` or `statistics.json` or drop a setting, and two imports
  of the same dictionary no longer corrupt it.
- Dictionaries and settings that start with a UTF-8 byte order mark load, and so do archives with empty compressed
  files.
- Russian pronouns no longer cost up to 100 ms per lookup, long entries render several times faster, and a popup that
  already shows everything is not rendered a second time.
- A crafted dictionary can no longer hang the popup (furigana) or crash the daemon.
- Structured-content styles such as `transparent`, `inherit` or `none` no longer turn a definition into raw tags.
- Translation no longer drops words from a sentence that repeats a phrase.
- Anki: cards get the sentence the word is in, not the first one on the line; cloze templates such as
  `{{c1::{expression}}}` are filled; text from the screen or a dictionary is escaped, so `<int>` shows and no markup
  runs; check marks survive moving the pointer; a deck list that fails to load (Anki at its profile chooser) no longer
  empties the chosen deck; `anki.add` fetches no audio when audio is off.
- A client that stops reading no longer stalls the daemon, and `popup.show` while the desktop is busy no longer
  writes into freed memory.
- The setup wizard waits for each dictionary to be imported before it restarts the daemon.
- Downloads that stall end after 30 s instead of keeping updates and setup busy, and a dictionary's update check reads
  at most 4 MB.
- Installing OCR and a translation model at once no longer unpacks ONNX Runtime twice.
- **Fix issues** no longer pauses scanning again, and the Dictionaries page changes the dictionary you clicked even
  right after an import.
- Holding the trigger while settings change no longer stops lookups or leaves the popup up after the release.
- The diagnosis zip leaves out the AnkiConnect key, and `lexiglancectl` replaces control characters in what it prints.
- Linux: a terminal of another AppImage (an editor's, for example) no longer makes Lexiglance take that AppImage for
  its own when it updates, uninstalls or starts the daemon.
- Linux: the AppImage no longer looks for libraries in the folder it is started from.
- Linux: without `XDG_RUNTIME_DIR`, the settings window and `lexiglancectl` refuse a daemon socket another user made,
  and the settings window's own socket is no longer in the shared `/tmp`.
- Linux: AT-SPI reads Flatpak applications, and no longer reads a window hidden behind one without a process id.
- Linux: Wine games in override-redirect windows match the default OCR windows, and OCR reads 30-bit and 16-bit
  displays correctly.
- Linux: the updater and other programs the daemon starts no longer inherit its blocked signals.
- Linux: pronunciation audio over HTTPS works with the AppImage where the certificates are kept elsewhere (openSUSE),
  and older libcurl is held to HTTP and HTTPS as well.
- Linux: Health no longer says no audio player is installed when `gst-play-1.0` or `pw-play` plays the audio.
- PaddleOCR reads lines again once the popup no longer covers them, and no longer returns text from an earlier frame.
- Statistics no longer re-sort every word on each new word once 2000 are counted, and count new words again.
- Windows: UI Automation calls time out on a hung application instead of stalling lookups.
- Windows: touchpad scrolling in the popup moves by the amount scrolled, and a word wrapped across lines gets a
  highlight on each line.
- Windows: statistics are saved at logoff and shutdown, and recording a key chord no longer ends at the first key let
  go.
- `.github/scripts/dev-install.sh` installs service files that start the daemon from the prefix it installs to.

## [1.3.6] - 08:24 CEST 30-10-2026

### Fixed

- A disk that fills up while the settings or statistics are saved no longer leaves them empty: the saved ones stay.
- Without `XDG_RUNTIME_DIR`, the daemon no longer uses a `/tmp` folder (or a link) that belongs to another user, which
  could have had it write its lock file over one of yours.
- Updating or uninstalling no longer stays busy for good when `pkexec` cannot start.
- Pronunciation audio and Anki answers stop at 64 MB however much a compressed answer would grow (the AppImage's older
  libcurl only checked the size a server announced).

## [1.3.5] - 14:00 CEST 15-10-2026

General improvements to auto-replacement on update + better branding.

- Daemon now gets properly replaced when an update happens.
- Look interval reduced from 10 min -> 1 min for faster update/replacement detection.
- GUI automatically restarts on update.
- Updated the icons

## [1.3.4] - 21:00 CEST 05-10-2026

Adjustments so you can run as administrator in order to get words from higher elevation programs.

- Windows: **Overview -> Run as administrator**, for games that run as administrator (Windows keeps their keys from
  Lexiglance otherwise). Windows asks once; Health points to it when such a program is in front.
- Windows: the installer starts with a welcome page, and Lexiglance comes to the front afterwards instead of flashing in
  the taskbar.
- The popup goes when you let go of the trigger, unless the pointer is on it (move onto it first to click an entry).
- Windows: the daemon no longer stops answering when something checked on it at the wrong moment.
- The autostart and menu entry follow the copy installed last; after an update only what changed is shown.

## [1.3.3] - 14:00 CEST 21-09-2026

Miscellanous fixes.

## [1.3.2_1] - 13:10 CEST 21-09-2026

Quick hotfix to resolve icon issues.

## [1.3.2] - 10:50 CEST 21-09-2026

Quick hotfix to resolve focus issues.

- The settings window no longer jumps to the front every six hours when the update check runs.

## [1.3.1] - 10:15 CEST 21-09-2026

- Manual colour picking no longer obscures text (Windows)
- The trigger mends itself within a second when a key release or the raw-input registration goes missing,
  instead of staying stuck until a restart. (Windows)
- OCR: a line the detector cuts in two on the same row (at a bracket, at a quotation mark) reads as one run of text
  again, not just the piece before the cut.

## [1.3.0] - 01:00 CEST 21-09-2026

- You are now able to translate sentences using scroll-wheel selection.
- Russian, Ukrainian, Korean and Greek: pointing anywhere in a word looks up the whole word (книгу, not игу).
- OCR keeps the spaces between words, ends the highlight on the word's own ink, mends letters read in the wrong script
  and reads game fonts far better (Russian errors down from about 210 to 79 in 1800 letters); a caption, a smaller line
  or a second column no longer reads as the sentence going on.
- Statistics page now looks way better.
- Updates install in the background even with the settings window closed; Fedora gets an `.rpm` package.
- Uninstalling from **Overview**, **Settings -> Apps** on Windows or `lexiglancectl uninstall`.
- The first-run setup, redone, ending on a sentence to try the popup on; every language now has such an everyday
  `example_sentence`, which Health translates as its test.
- Fixes: the Linux programs go by their own names again (a stray daemon was not ended, Health and the install scripts
  missed them); a dismissed popup could come back; clicking an entry under a wheel selection acted on the one below it;
  the AppImage's autostart ran the daemon from its temporary mount.

## [1.2.0] - 18:00 CEST 18-09-2026

Updates and bugfixes reported from: https://github.com/MattFor/lexiglance/issues/7

- Health also reports languages, recommended dictionaries still missing
  for the preferred language, and whether the data, log and download folders can be written.
- No more copy system information within about, now it generates a full zip file raedy to share with all relevant
  information.
- First-run setup: Welcome → choose languages → dictionaries and OCR install themselves.
- Modifier and mouse keys are shown with everyday names program-wide (Left Alt, Left Ctrl, Left Win / Left Super,
  Caps Lock, Left click, and so on). Config files still accept the older spellings.
- Scanning: Preferred language can be chosen among those turned on (needed when scripts overlap, e.g. Russian and
  Ukrainian). Turning a language off moves Preferred to another that is still on. A note says at least one language
  must stay on.
- Health warns when OCR models are installed for some enabled languages but not others.
- Health: "Show the N passed checks too" stays above the list instead of jumping under new rows.
- Scrolling the page under the pointer (without expanding the looked-up length) closes the popup.
- When accessibility returns only English chrome beside an image, OCR still runs so README figures and similar work.
- Windows: after dismissing the popup with a click, holding the trigger (especially Win+Alt) could leave lookups
  working in the log while the popup never appeared again until restart. Focus changes while the trigger is held are
  ignored, and layered popups are shown again with `ShowWindow` after hide.
- The settings window is brought to the front when first-run or post-update setup opens.

## [1.1.0] - 22:20 CEST 16-09-2026

- Statistics page: lookups, languages, sources and recent days, kept locally (optional).
- Middle-click in the popup plays the pronunciation under the pointer. Speaker and Anki buttons are larger by default;
  Appearance → Shown → Button size sets how large.
- The popup closes when another window takes the keyboard (for example Alt+Tab).
- Highlight padding can be set sideways and vertically separately, including negative values.
- Daemon and application logs (`daemon.log`, `application.log`) with wall-clock times, thread names and richer detail;
  linked from About → Files.
- Help: click a number field, then use the wheel to change it quickly; 0 means automatic where the field says so.
- Windows: OCR installs the Visual C++ Redistributable when needed (health check, Download PaddleOCR, the setup, and
  silent self-updates). Lexiglance restarts on the new runtime by itself.
- Overview → Health → Fix issues carries out every automatic fix at once.
- About shows build channel (stable/dev) and platform beside the version.
- Overview tagline sits beside the Lexiglance title; Text capture tile wraps the bracketed detail onto its own line.
- Windows: each pronunciation clip uses its own temp file, so replay no longer fails after the first play.
- Windows: the Windows key is shown as Win rather than Super in settings, health, help and the log.
- Windows: optional Scanning setting to keep the wheel from the window underneath while it changes looked-up length (off
  by default; see docs/anticheat.md).
- Health and About turn download addresses into links; capture failures are logged as warnings under Recent problems.

## [1.0.1] - 23:15 CEST 14-09-2026

- Windows: PaddleOCR no longer fails after **Download PaddleOCR** with "Unsupported model IR version: 10, max
  supported IR version: 9". Lexiglance used the older ONNX Runtime that Windows keeps for itself; it now uses only the
  one it downloads. On Linux too, OCR downloaded while Lexiglance runs works without restarting it.
- Help: on the first start, a short card lists what you can do and where. **Help**, at the bottom left, shows it
  again.
- **Overview -> Startup -> Also start this window, hidden in the tray**: the settings application starts at login as a
  tray icon.
- Every page updates as things change: OCR's state right after a download, the health checks, About, and Anki when it
  starts or closes. No need to switch pages.
- The mouse wheel scrolls every page again; before, it did nothing until a page's scroll bar had been clicked.
- Downloads show one steady progress bar with the sizes on it, instead of text that jumped between files.
- Updates: **Overview -> Updates** installs the newest release (**Update to …**, or **Reinstall …** when this is
  already it) and, unless turned off, does so on its own. Each copy gets the build it was installed from: the Windows
  setup, the portable .zip, the AppImage or the .deb (which asks for your password), checked against the release's
  SHA256SUMS, then Lexiglance opens again.

## [1.0.0] - 20:00 CEST 14-09-2026

First public release.

- System-wide pop-up dictionary for Linux (X11) and Windows 10 and 11: hold the trigger keys and point at a word in any
  application.
- Japanese, Russian, Ukrainian, Korean and Greek. Each language is a JSON file, and you can
  add your own without rebuilding.
- Yomitan dictionaries, compiled into memory-mapped indexes for lookups in microseconds. Recommended dictionaries for
  each language install in one click.
- Finds inflected words: about 400 Japanese and 500 Russian rules, plus the inflected forms Wiktionary dictionaries
  list.
- Reads text through accessibility (AT-SPI, UI Automation), or with OCR (PaddleOCR or Tesseract) in games, images and
  videos.
- Pronunciations from JapanesePod101, Wikimedia Commons or a custom server, and Anki cards through AnkiConnect.
- Popup designs, colour schemes, themes and highlight styles.
- A health check that finds problems and offers fixes.
- `lexiglancectl` for scripts, and service files for systemd, runit, OpenRC, dinit, s6 and XDG autostart.

[2.1.0]: https://github.com/MattFor/lexiglance/releases/tag/v2.1.0
[2.0.1]: https://github.com/MattFor/lexiglance/releases/tag/v2.0.1
[2.0.0]: https://github.com/MattFor/lexiglance/releases/tag/v2.0.0
[1.6.3]: https://github.com/MattFor/lexiglance/releases/tag/v1.6.3
[1.6.1]: https://github.com/MattFor/lexiglance/releases/tag/v1.6.1
[1.6.0]: https://github.com/MattFor/lexiglance/releases/tag/v1.6.0
[1.5.0]: https://github.com/MattFor/lexiglance/releases/tag/v1.5.0
[1.4.1]: https://github.com/MattFor/lexiglance/releases/tag/v1.4.1
[1.3.9]: https://github.com/MattFor/lexiglance/releases/tag/v1.3.9
[1.3.8]: https://github.com/MattFor/lexiglance/releases/tag/v1.3.8
[1.3.7]: https://github.com/MattFor/lexiglance/releases/tag/v1.3.7
[1.3.6]: https://github.com/MattFor/lexiglance/releases/tag/v1.3.6
[1.3.5]: https://github.com/MattFor/lexiglance/releases/tag/v1.3.5
[1.3.4]: https://github.com/MattFor/lexiglance/releases/tag/v1.3.4
[1.3.3]: https://github.com/MattFor/lexiglance/releases/tag/v1.3.3
[1.3.2_1]: https://github.com/MattFor/lexiglance/releases/tag/v1.3.2_1
[1.3.2]: https://github.com/MattFor/lexiglance/releases/tag/v1.3.2
[1.3.1]: https://github.com/MattFor/lexiglance/releases/tag/v1.3.1
[1.3.0]: https://github.com/MattFor/lexiglance/releases/tag/v1.3.0
[1.2.0]: https://github.com/MattFor/lexiglance/releases/tag/v1.2.0
[1.1.0]: https://github.com/MattFor/lexiglance/releases/tag/v1.1.0
[1.0.1]: https://github.com/MattFor/lexiglance/releases/tag/v1.0.1
[1.0.0]: https://github.com/MattFor/lexiglance/releases/tag/v1.0.0
