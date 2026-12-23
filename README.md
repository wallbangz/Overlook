# Overlook

Overlook is a living clock for the Windows 11 desktop. It sits on your wallpaper, below the desktop icons and every window, takes its colour from the wallpaper behind it, and keeps the weather and what's playing in view. It can bring the weather onto the wallpaper itself, with clouds, rain, snow, fog and storms that follow the real forecast, and it can double as your screensaver. It runs on the desktop only, not on the Windows lock screen, which doesn't allow other apps.

![The clock on a dark gradient wallpaper: date, time, a weather line and a now-playing line](docs/screenshot.png)

Overlook is new. If you try it, please [tell me how it went](#feedback).

## Features

- **A lock-screen look, on the desktop**: the date over a large time, centred on each monitor, a style that began with the macOS lock screen.
- **Matches your wallpaper**: light or dark text chosen automatically, tinted toward the wallpaper's colour, and updated when the wallpaper or slideshow changes. On a busy wallpaper, such as bright sky through leaves, the shadow and the smaller lines get stronger so everything stays readable.
- **Smooth minute changes**: digits that stay slide into place and new ones fade in, at your display's refresh rate.
- **Weather**: temperature and high/low, plus extras only when they matter (feels-like, wind, rain, UV, air quality, sunrise or sunset). No account or API key.
- **Weather effects** (new in 0.4, off by default): soft clouds, fog, drizzle, rain, sleet, hail, thunderstorms with lightning and snow drift over the wallpaper, below the clock and icons, following the current weather and the wind, fainter and bluer at night. Two styles: **Smooth**, or **Paper**, with flat cut-out shapes. Clear days can have a sun, and clear nights a moon. Or pick one effect to keep. Windows animates them, so Overlook itself uses almost no CPU while they run (what falls, rain, snow and hail, is drawn by Overlook on the GPU, for a few percent of one core, up to about 9% for snow), and they pause behind maximised or full-screen windows and in Energy Saver, and on battery or over Remote Desktop unless you let them run there.
- **A settings window that fits Windows 11**: Mica backdrop, light and dark, page transitions like Windows' own Settings, a live preview of the clock over your wallpaper, and links to Windows' own related settings.
- **Now playing**: the artist and track from Spotify and other music apps, dimmed while paused.
- **Several monitors**: a clock on each, with its own settings, sharp at any display scaling.
- **OLED care**: an optional slow pixel shift and night dimming.
- **Screensaver**: the same clock on a black screen or your darkened wallpaper, centred and drifting slowly up, down and sideways (or only up and down, or still). Windows can lock the PC when it ends.
- **Update notices**: once a day it asks GitHub whether a newer release is out, and offers it in the tray menu and on the General page, with the download's SHA-256 so you can check it. It never downloads or installs anything by itself.
- **Light**: one small exe with no installer. Over an hour it averages about 0.2 s of CPU per minute (under 0.4% of one core) and sleeps in between. It hands its memory back after each minute change, so Task Manager usually shows under 2 MB. The animation runs in Windows' compositor, and the clock pauses while the screen is off or locked.

| The minute changes | The wallpaper changes |
|---|---|
| ![14:19 turns into 14:20: the 14: slides into place while 19 fades into 20](docs/demo-minute.gif) | ![The wallpaper fades from dark to light and the clock fades from light to dark text with it](docs/demo-wallpaper.gif) |

**The weather through a day**: extras appear only when they matter (UV and air quality on a hot day, the hour rain is likely, wind and feels-like, the coming sunset, the moon's phase at night).

![The weather line changing through a day: clear; hot with UV 9 and poor air; 70% rain at 16:00; windy with feels-like; sunset at 21:05; a clear night with the moon](docs/demo-weather.gif)

**Weather effects**: turn them on under Settings › Weather. They follow the real weather, or show one effect of your choice.

<table>
<tr><th>Rain</th><th>Snow</th><th>Thunderstorm</th></tr>
<tr>
<td><img src="docs/demo-rain.gif" width="280" alt="Rain streaks slanting with the wind under darker clouds, behind the clock"></td>
<td><img src="docs/demo-snow.gif" width="280" alt="Soft snowflakes in three layers swaying down behind the clock"></td>
<td><img src="docs/demo-thunder.gif" width="280" alt="Storm clouds over a light wallpaper, lit up by a lightning glow"></td>
</tr>
</table>

## Install

1. Download `Overlook.zip` from [Releases](../../releases) and unzip it to a folder you'll keep, e.g. `%LOCALAPPDATA%\Overlook`. What's new in each version: [CHANGELOG.md](CHANGELOG.md).
2. Run `Overlook.exe`. It isn't code-signed yet, so Windows SmartScreen may warn the first time: choose **More info**, then **Run anyway**.
3. To start it with Windows, turn on **Start with Windows** in Settings › General.
4. Optional, the screensaver: open Settings > Screensaver and press **Use as screensaver…**. It copies `Overlook.exe` to `Overlook.scr` in the same folder (or in `%APPDATA%\Overlook` if that folder is read-only) and opens Screen Saver Settings with Overlook selected; press OK there. (By hand: copy it yourself, right-click `Overlook.scr` and choose **Install**.) The copy is refreshed when the clock starts, so updates reach it. It uses the clock's settings. To have Windows lock the PC when the screensaver ends, tick **On resume, display logon screen** in Screen Saver Settings.

Needs Windows 11 (x64). To remove it, choose **Exit** in the tray menu and delete the folder.

## Settings

Right-click the tray icon and choose **Settings…**. Every change shows on the clock straight away.

![The settings window on its Look page: vertical position, time and date size, text colour, auto-contrast, tint and opacity](docs/settings.png)

| Page | What you can change |
|---|---|
| **Clock** | 24-hour or 12-hour time with AM/PM, leading zero, fixed-width digits (the time keeps still, its colon in the middle), date format and language (with a preview of today), the minute transition |
| **Look** | A live preview of the clock over the monitor's wallpaper, vertical position, time and date size, text colour, auto-contrast (dark text on bright wallpapers), tint, opacity, the weather and now-playing lines' opacity, shadow, adapting to busy wallpapers, night dimming and its opacity, pixel shift for OLED screens |
| **Weather** | Your city and °C or °F. **Show the weather line** opens its own page (**Weather › Weather line**): on or off, and the extras: chance of rain, feels like, wind, UV, air quality, sunrise and sunset. **Weather effects** opens its own page (**Weather › Effects**): on or off, the real weather or one effect of your choice (the clock then says so under its text), the style (Smooth or Paper), a sun on clear days and a moon on clear nights, opacity, lightning, running on battery or over Remote Desktop |
| **Now playing** | The now-playing line on or off, which apps it listens to, how long it stays after you pause |
| **Screensaver** | A preview, the background (black, or the wallpaper darkened, and how much), where the clock sits (centred, or as on the desktop), how it moves (up, down and sideways, only up and down, or still) and how often, whether monitors with a hidden desktop clock show it, and a **Use as screensaver…** button that installs it |
| **General** | The same on every monitor: **profiles**, which monitors show a clock, Start with Windows, checking for updates (once a day, or now), a button to get the latest release and its SHA-256 to check the download, a diagnostic log for bug reports, and **Restore default settings** |
| **About** | Version, links to the source and issues, credits |

- **One monitor at a time:** pick a monitor under **Settings for** to give it its own values (app-wide settings, such as the weather city, stay shared and can be changed from any monitor). A setting a monitor overrides gets a dot, and a line under its card with **Reset**; under *All monitors* the window tells you which monitor keeps its own value (**Use for all** removes those).
- **Undo changes** puts everything back as it was when you opened the window. **Restore default settings**, on the General page, puts everything back as on first install, and keeps your settings as a profile first.
- **Profiles**, on the General page, keep several setups, such as one for work and a dimmer one for the evening. Switch between them there or from the tray menu; changes are saved in the one in use.
- **Cards that open:** the less used settings are inside the card they belong to: click its chevron. The links after **In Windows:** at the bottom of a page open Windows' own pages (background, colours, display, screen saver, power). In **Weather › Weather line** and **Weather › Effects**, go back with the title, Alt+Left, Backspace, Esc or the mouse back button.
- It uses the Mica backdrop on Windows 11, follows Windows' light and dark mode and high contrast, works from the keyboard, and works with screen readers.

Everything is stored in `Overlook.ini` next to the exe (or in `%APPDATA%\Overlook` if that folder is read-only, such as under Program Files; then edit the copy there, as Settings › General shows). The window edits it in place and keeps your comments. For the less common settings (gaps, letter spacing, shadow detail, thresholds, OpenType features), choose **More settings in Overlook.ini** in the settings window; changes apply as soon as you save. Any setting can be different on one monitor:

```ini
[Monitor primary]
VerticalPosition=30
ShowWeather=0
```

Every setting is explained in the file itself and in [docs/DETAILS.md](docs/DETAILS.md).

## Feedback

Overlook has only been tested on a few setups so far, so reports from yours are very welcome:

- **Something looks wrong?** [Open an issue](../../issues/new) with a screenshot, your Windows version and your display scaling. For problems that come and go, turn on **Diagnostic log** under Settings › General and attach `Overlook.log`; place names, wallpaper names and track titles in it are masked. For weather effects, press **Ctrl+Shift+D** in the settings window and use **Copy report** on the Debug page.
- **Missing something?** Feature requests are welcome too, from small tweaks to new lines of information.
- **Want to help?** Pull requests are welcome. For bigger changes, open an issue first so we can agree on the approach.

## How it works

- It's a window inside the Windows desktop itself, between the wallpaper and the icons. So it never covers your apps, and it shows when you press Win+D.
- Text is drawn with Direct2D and DirectWrite, using the Inter typeface built into the exe. The minute animation runs in the Windows compositor, so the app does no work while it plays.
- The text colour comes from the part of the wallpaper behind the clock.
- Each line is centred by its visible outline rather than by font measurements. A built-in self-test checks every minute of the day and every date of a year.
- Weather comes from [Open-Meteo](https://open-meteo.com) every 30 minutes. Only your city name (once) and its coordinates are sent.
- The update check sends one anonymous request a day to GitHub's API (`api.github.com`), with a generic user agent and nothing about you or your PC. Turn it off on the General page.
- Weather effects are drawn once as soft shapes and animated by the Windows compositor, the same way as the minute change (rain's streaks are drawn by Overlook itself, 60 times a second at half resolution). They sit on the desktop layer under the clock, so they never cover your apps.
- Now playing listens to Windows' media controls, the same source as the volume flyout, with no polling.

More detail: [docs/DETAILS.md](docs/DETAILS.md).

## Build

Run `build.cmd`. It needs Visual Studio 2022 or later (any edition, or the Build Tools) with **Desktop development with C++**, and finds it by itself. The output is `bin\Overlook.exe`. GitHub Actions builds every push, runs `--ini-test`, `--update-test` and `--weather-test` (a failure fails the build; the reports are kept as the `selftest` artifact), and attaches a zip to each `v*` release.

## Credits and licence

- Code: MIT licence, see [LICENSE](LICENSE).
- [Inter](https://rsms.me/inter/) typeface by Rasmus Andersson, under the SIL Open Font License 1.1 ([fonts/OFL.txt](fonts/OFL.txt)).
- [Weather data by Open-Meteo.com](https://open-meteo.com/), licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Their free API is for non-commercial use.
- Inspired by the macOS lock screen; not affiliated with Apple.
