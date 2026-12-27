# Roadmap

## Known limitations

- VTE terminals (GNOME Terminal, Xfce Terminal) that draw ambiguous-width characters wide, which is not the default,
  give the wrong places for Cyrillic text: the lookup then takes a word to the right of the pointer.
- OCR can confuse similar kanji in very small pixel fonts, and it skips lettering drawn as artwork.
- On Windows the window under the pointer scrolls while the wheel changes the looked-up length, and Notepad on
  Windows 10 can only be read with OCR.
- On X11, games built on SDL 3 (Counter-Strike 2, for one) and Qt 6 programs still scroll while the wheel changes the
  looked-up length. The length keys change it without the wheel, and **Also try to stop games from scrolling** is a best
  effort for such games.
- Wayland: Hyprland, GNOME and KDE Plasma are supported natively. On GNOME 46 and older the trigger does nothing on a
  Wayland session, and over native GNOME windows the trigger is a switch and Super + wheel stays GNOME's. Other Wayland
  desktops, Sway among them, run through XWayland and see only XWayland windows ([porting.md](porting.md#wayland)).

## Planned

- Looking up words inside the popup.
- Kanji cards for Anki.
- Images from dictionary entries in the popup.
- Pitch accent graphs.
- Native support for more Wayland desktops ([porting.md](porting.md#wayland)).
- Looking up a selection at the right place over native GNOME windows.
- More languages. Chinese needs its own handling.
- Separable verbs in German: `ruft ... an` as `anrufen`.
- A setting for the preferred language when several languages share a script.
