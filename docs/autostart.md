# Starting the daemon automatically

`lexiglanced` belongs to the graphical session: it needs `DISPLAY` (X11) and must run as the desktop user, not as root. Pick one
of the ways below; the first works everywhere.

Installed files live in `<prefix>/share/lexiglance/services/` (the systemd unit also in `<prefix>/lib/systemd/user/`),
with the daemon's installed path already filled in. That path is the prefix the build was configured with: the release
`.tar.gz`'s files start `/usr/bin/lexiglanced`, so edit them after
unpacking it elsewhere.

## Desktop autostart (any desktop, recommended)

**Overview -> Start Lexiglance automatically when I log in** in the settings application writes
`~/.config/autostart/lexiglance-daemon.desktop` (on Windows the `Run` registry key, on macOS a LaunchAgent). Every
XDG desktop starts it with the session. The same file ships as `services/xdg/lexiglance-daemon.desktop`.

**Also start this window, hidden in the tray**, below it, adds `~/.config/autostart/lexiglance-tray.desktop` (on
Windows the `Lexiglance tray` value of the same key), which starts the settings application with `--tray`.

Both, and the applications menu entry, start the copy of Lexiglance that was installed last. A release (the AppImage,
a package, the Windows setup or portable folder, an installed prefix) points them at itself when it starts, and stops
another copy's settings window and daemon, so the one just installed is the one that runs. A copy run from its build
tree leaves them alone, unless they start a program that is gone; `.github/scripts/dev-install.sh` (or `.ps1`) puts
them back on the build it installs with `lexiglance --claim-entries`. Whether each one is on stays as the user chose. On
Linux the menu entry is any entry that starts Lexiglance, whatever it is called and in whichever applications folder:
one made by hand, or by AppImageLauncher, is pointed at the new copy only once the program it starts is gone, and of an
entry changed by hand only the program changes. An
AppImage alone in a folder of its own beside the one that holds the AppImages (`~/Applications` next to `~/applications`,
say) moves there first. On Linux, a copy replaced while it runs (the AppImage file, a package or `.tar.gz` installed
over it, a rebuild) switches to the new version by itself: the daemon within two minutes, the window right after.

## Run as administrator (Windows)

While a program that runs as administrator is in front (many games and their launchers do), Windows keeps its keys
and clicks from programs that do not, so the trigger does nothing over it; Health names such programs. **Overview ->
Run as administrator** makes the trigger work there too. Windows asks once, when it is turned on. That:

- copies `lexiglanced.exe`, its libraries and ONNX Runtime (when it is downloaded) to
  `%ProgramFiles%\Lexiglance as administrator\<account>`, which only administrators can change;
- sets up a scheduled task, `Lexiglance as administrator (<user>)`, which starts that copy with the highest privileges.

From then on a daemon started without them (by the autostart above, the settings application or `lexiglanced
--replace`) starts that task and makes way for the daemon it starts, with no prompt. The settings application itself
runs as before. The task starts on demand only, as its user, in that user's session. The user may start and delete it;
to change it takes an administrator.

After an update, or when ONNX Runtime is downloaded later, the copy is an old one. Lexiglance then runs without
administrator rights (after an update) or without PaddleOCR and translation (without ONNX Runtime), and Health offers
**Run as administrator**, which makes a new copy: Windows asks again. The new version deletes the task when it first
starts, so that no program can start the old copy. The same happens once when the option was set up by version 1.6.3 or
older, whose task started the program in the user's own folder.

Turning the option off, uninstalling, or `lexiglanced --run-as-administrator off` deletes the task, and the copy too
when Windows' prompt is approved. A copy that stays is not started by anything. `lexiglanced --run-as-administrator
status` shows what the task starts.

### What other programs can do with it

Programs of the same user can change that user's files and environment, and send requests to the daemon. None of that
gives them the rights of an administrator:

- The copy uses its administrator rights only to start itself again without them. What stays is the high integrity
  level, which is what Windows goes by for keys and for text on the screen. Files are read, written and deleted with the
  rights of the user, wherever a link leads.
- It takes nothing from the environment: Windows itself says where the folders of the user are.
- It loads libraries only from its own folder, from Windows, and from a Tesseract installed in `%ProgramFiles%`.
- It starts no program. Formats that Windows cannot play stay silent, and the settings application and the daemon that
  makes way look for updates in its place.
- Developer mode is off, and keys typed into a program that runs as administrator are not recorded for a shortcut.
  Over such a program, the settings application is not told that the trigger is held or what was looked up.
- A daemon in any other folder does not keep administrator rights: it starts itself again without them. This does not
  apply where User Account Control is off, as every program is an administrator there.

What vouches for the copy is the approved prompt: Windows asks about the program that is in the user's folder at that
moment. Lexiglance is not signed, so approve the prompt only on a computer that is trusted. The daemon still reads files
that other programs can change (settings, dictionaries, models) at the high integrity level, so leave the option off
where no program needs it.

## systemd (user service)

```sh
systemctl --user enable --now lexiglanced.service
```

The unit is bound to `graphical-session.target`, so it starts and stops with the desktop session. If the session
does not import `DISPLAY` into the user manager, add `systemctl --user import-environment DISPLAY XAUTHORITY` to the session
startup.

## runit (Void Linux and others)

runit services run as root by default; run a per-user supervision tree from the session instead:

```sh
mkdir -p ~/.local/service
cp -r <prefix>/share/lexiglance/services/runit/lexiglanced ~/.local/service/
# in the session autostart (e.g. ~/.xinitrc, or the desktop's autostart settings):
runsvdir -P ~/.local/service &
```

With [turnstile](https://github.com/chimera-linux/turnstile), copy the directory to `~/.config/service/` instead.
`sv status ~/.local/service/lexiglanced` shows its state.

## OpenRC (user services, OpenRC 0.60+)

```sh
mkdir -p ~/.config/rc/init.d
cp <prefix>/share/lexiglance/services/openrc/lexiglanced ~/.config/rc/init.d/
rc-update --user add lexiglanced default
```

If the user service manager does not know the display, add `export DISPLAY=:0` to `~/.config/rc/conf.d/lexiglanced`.

## dinit (user services)

```sh
mkdir -p ~/.config/dinit.d
cp <prefix>/share/lexiglance/services/dinit/lexiglanced ~/.config/dinit.d/
dinitctl enable lexiglanced
```

## s6 / s6-rc

`services/s6/lexiglanced/` is an s6-rc long-run service definition (`type`, `run`). Add it to a user s6-rc source
directory, compile the database and start it with `s6-rc -u change lexiglanced`.

## Checking

`lexiglancectl status` answers once the daemon runs. Its log goes to standard error, which the service manager keeps
(`journalctl --user -u lexiglanced`, `svlogd`, ...); add `--verbose` to the command for debug output.
