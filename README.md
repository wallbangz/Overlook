<p align="center"><img src="docs/icon.png" width="96" alt="The Overlook icon: a clock rising behind a green hill"></p>

<h1 align="center">Overlook</h1>

<p align="center"><b>A living clock for your Windows 11 desktop.</b></p>

<p align="center">It sits on your wallpaper, below the icons and every window, takes its colour from the wallpaper, and keeps the weather and what's playing in view. It can also bring the real weather onto the wallpaper, and double as your screensaver.</p>

<p align="center"><a href="../../releases/latest/download/Overlook.zip"><img src="docs/download.svg" width="269" alt="Download for Windows 11"></a></p>

<p align="center">Free and open source, one small exe with no installer.</p>

<p align="center"><a href="#features">Features</a> · <a href="#install">Install</a> · <a href="#settings">Settings</a> · <a href="#feedback">Feedback</a> · <a href="CHANGELOG.md">What's new</a></p>

![The clock over green hills at dusk in the rain: date, time, a weather line and a now-playing line, with clouds drifting behind them](docs/screenshot.png)

**Weather effects**, such as rain, snow and thunderstorms: they follow the real forecast. Turn them on under Settings › Weather.

<p align="center">
<img src="docs/demo-rain.gif" width="274" alt="Rain streaks slanting with the wind under darker clouds, behind the clock">
<img src="docs/demo-snow.gif" width="274" alt="Snowflakes, near and far, wandering down behind the clock">
<img src="docs/demo-thunder.gif" width="274" alt="Storm clouds over a light wallpaper, lit up by a lightning glow">
</p>

Overlook is new. If you try it, please [tell me how it went](#feedback).

## Features

- **A lock-screen look, on the desktop**: the date over a large time, centred on each monitor, a style that began with the macOS lock screen. Or a smaller clock in any corner. Whatever changes, such as the minute or the song, rolls over like on a counter, or fades.
- **Matches your wallpaper**: light or dark text, tinted toward the wallpaper's colour, updated when the wallpaper or slideshow changes. Where the wallpaper needs it, the shadow gets stronger, and Settings tells you when your opacity makes text hard to read.
- **Weather**: temperature and high/low (or just the temperature), plus extras only when they matter (rain, feels-like, wind, UV, air quality, sunrise or sunset). No account or API key: just type your city.
- **Weather effects** (off by default): clouds, fog, drizzle, rain, sleet, hail, snow and thunderstorms drift over the wallpaper, below the clock and icons, following the real weather and wind. Clear days have a sun, and clear nights the moon in its real phase, among stars. Two styles: **Smooth**, or **Paper**, with flat cut-out shapes. Or pick one effect to keep. They pause behind maximised windows and, unless you say otherwise, on battery.
- **Screensaver**: the same clock on a black screen or your darkened wallpaper, drifting slowly to spare OLED screens, with the weather and what's playing.
- **Now playing**: the song and artist from Spotify and other music apps, dimmed while paused.
- **Several monitors**: a clock on each, with its own settings, sharp at any display scaling.
- **OLED care**: an optional slow pixel shift and night dimming.
- **Profiles**: keep several setups, such as one for work and a dimmer one for the evening, and switch from the tray menu.
- **A settings window that fits Windows 11**: light and dark, with a live preview of the clock over your wallpaper.
- **Light**: one small exe with no installer. It sleeps between minute changes and pauses while the screen is off or locked.

**The minute changes, and the wallpaper changes**: the time rolls like on a counter, and the text takes a new colour with the wallpaper.

<p align="center">
<img src="docs/demo-minute.gif" width="400" alt="14:19 turns into 14:20: the 14: stays, and 19 rolls up out of sight as 20 comes in from below">
<img src="docs/demo-wallpaper.gif" width="400" alt="The wallpaper fades from dark to light and the clock fades from light to dark text with it">
</p>

**The weather through a day**: extras appear only when they matter (UV and air quality on a hot day, the hour rain is likely, wind and feels-like, the coming sunset, the moon's phase at night).

<p><img src="docs/demo-weather.gif" width="1012" alt="The weather line changing through a day: clear; hot with UV 9 and poor air; 70% rain at 16:00; windy with feels-like; sunset at 21:05; a clear night with the moon"></p>

## See it in motion

The weather effects in both styles, and the clock in its corners. The sound and the gliding clock are only in the video.

https://github.com/user-attachments/assets/13ab841b-f154-4513-b5a0-dabc228a8605

## Install

1. Download [Overlook.zip](../../releases/latest/download/Overlook.zip) and unzip it to a folder you'll keep, e.g. `%LOCALAPPDATA%\Overlook`. Older versions are under [Releases](../../releases), and what's new in each is in [CHANGELOG.md](CHANGELOG.md).
2. Run `Overlook.exe`. It isn't code-signed yet, so Windows SmartScreen may warn the first time: choose **More info**, then **Run anyway**.
3. Right-click the tray icon and choose **Settings…**. Type your city on the **Weather** page to get the weather, and turn on **Start with Windows** on the **General** page if you want it.

Needs Windows 11 (x64). Overlook runs on the desktop only, not on the Windows lock screen, which doesn't allow other apps.

**Screensaver** (optional): in Settings › Screensaver press **Use as screensaver…**, then **OK** in the Windows dialog that opens. Tick **On resume, display logon screen** there if Windows should lock the PC when it ends.

**Updating**: Overlook checks GitHub once a day and tells you in the tray menu when a new version is out. It never installs anything by itself: download the new zip, choose **Exit** in the tray menu, unzip it over the old files and run `Overlook.exe` again. The General page shows the zip's SHA-256 if you want to check the download. Your settings are kept, and the screensaver is updated too.

**Removing**: turn off **Start with Windows**, pick another screensaver in Windows if you used Overlook's, choose **Exit** in the tray menu and delete the folder (and `%APPDATA%\Overlook`, if there is one).

## Settings

Right-click the tray icon and choose **Settings…**. Every change shows on the clock straight away.

![The settings window on its Look page: a live preview of the clock on a wallpaper, then its position, text size and text colour](docs/settings.png)

| Page | What you can change |
|---|---|
| **Clock** | 24-hour or 12-hour time, leading zero, date format and language, rolling or fading changes |
| **Look** | Position, time and date size, text colour, tint, opacity, shadow, night dimming, pixel shift |
| **Weather** | Your city, °C or °F, which extras the weather line shows, and the weather effects and their style |
| **Now playing** | On or off, song, artist or both, how wide a long title may get, which apps it listens to, how long it stays after you pause |
| **Screensaver** | Black or your wallpaper, where the clock sits, how it moves |
| **General** | Profiles, which monitors show a clock, Start with Windows, updates, a diagnostic log for bug reports, **Restore default settings** |
| **About** | Version, links, credits |

- **One monitor at a time:** pick a monitor under **Settings for** to give it its own values. **Reset** under a setting removes that monitor's value.
- **Undo changes** puts everything back as it was when you opened the window. **Restore default settings** puts everything back as on first install, and keeps your settings as a profile first.
- **Profiles** keep several setups. Changes are saved in the one in use.
- **After an update,** settings that came with it have a small **New** label until you use them once.
- **Cards that open:** the less used settings are inside the card they belong to: click its chevron.
- It works from the keyboard and with screen readers, and follows Windows' light and dark mode and high contrast.

Everything is stored in `Overlook.ini` next to the exe (or in `%APPDATA%\Overlook` if that folder is read-only). For the less common settings, choose **More settings in Overlook.ini** in the settings window; changes apply as soon as you save.

Every setting is explained in the file itself and in [docs/DETAILS.md](docs/DETAILS.md).

## Feedback

Overlook has only been tested on a few setups so far, so reports from yours are very welcome:

- **Something looks wrong?** [Open an issue](../../issues/new) with a screenshot, your Windows version and your display scaling. For problems that come and go, turn on **Diagnostic log** under Settings › General and attach `Overlook.log`; place names, wallpaper names and track titles in it are masked. For weather effects, press **Ctrl+Shift+D** in the settings window and use **Copy report** on the Debug page.
- **Missing something?** Feature requests are welcome too, from small tweaks to new lines of information.
- **Found a security problem?** Please report it privately: [SECURITY.md](SECURITY.md) says how.
- **Want to help?** Pull requests are welcome: [CONTRIBUTING.md](CONTRIBUTING.md) says how. For bigger changes, open an issue first so we can agree on the approach.

## How it works

- It's a window inside the Windows desktop itself, between the wallpaper and the icons, so it never covers your apps, and it shows when you press Win+D.
- The clock is drawn once a minute, and Windows animates the change. Weather effects are drawn once and moved by Windows too, except what falls: rain, snow and hail cost about 1 to 2% of one CPU core.
- Weather comes from [Open-Meteo](https://open-meteo.com) every 30 minutes. Only your city name (once) and its coordinates are sent.
- The update check sends one anonymous request a day to GitHub, with nothing about you or your PC. Turn it off on the General page.
- Now playing listens to Windows' media controls, the same source as the volume flyout.

More detail: [docs/DETAILS.md](docs/DETAILS.md).

## Build

Run `build.cmd`. It needs Visual Studio 2022 or later (any edition, or the Build Tools) with **Desktop development with C++** and a Windows 11 SDK, and finds it by itself from a plain Command Prompt. The output is `bin\Overlook.exe`. GitHub Actions builds and self-tests every pull request and every push to `main`, and attaches a zip to each release.

## Credits and licence

- Code: MIT licence, see [LICENSE](LICENSE).
- [Inter](https://rsms.me/inter/) typeface by Rasmus Andersson, under the SIL Open Font License 1.1 ([fonts/OFL.txt](fonts/OFL.txt)).
- The moon's face is drawn from the [CGI Moon Kit](https://svs.gsfc.nasa.gov/4720) by NASA's Scientific Visualization Studio, made with images from the Lunar Reconnaissance Orbiter.
- [Weather data by Open-Meteo.com](https://open-meteo.com/), licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Their free API is for non-commercial use.
- Inspired by the macOS lock screen; not affiliated with Apple.
